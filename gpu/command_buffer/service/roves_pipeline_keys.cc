// Copyright 2026 The Roves Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "gpu/command_buffer/service/roves_pipeline_keys.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/numerics/byte_conversions.h"
#include "base/synchronization/lock.h"
#include "base/system/sys_info.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/thread_annotations.h"
#include "base/time/time.h"
#include "base/trace_event/trace_event.h"
#include "gpu/command_buffer/service/gpu_switches.h"
#include "gpu/command_buffer/service/graphite_shared_context.h"
#include "third_party/skia/include/core/SkData.h"
#include "third_party/skia/include/gpu/graphite/ContextOptions.h"
#include "third_party/skia/include/gpu/graphite/PrecompileContext.h"

namespace gpu::roves {
namespace {

// File layout: "RVPK", the format version (uint32, little endian), then for
// every key its size (uint32, little endian) and its bytes. A key is Skia's
// own serialization, versioned by Skia: a key written by another Skia version
// fails to precompile and is skipped, so a stale file costs time, not
// correctness.
constexpr uint8_t kMagic[] = {'R', 'V', 'P', 'K'};
constexpr uint32_t kFormatVersion = 1;
constexpr size_t kHeaderSize = sizeof(kMagic) + sizeof(uint32_t);
constexpr int64_t kMaxFileSize = 32 * 1024 * 1024;
constexpr size_t kMaxKeySize = 64 * 1024;
// Precompilation runs beside the game's own startup; leave it some cores.
constexpr size_t kMaxPrecompileTasks = 4;

using Key = std::vector<uint8_t>;
using Keys = std::vector<Key>;

std::vector<uint8_t> Header() {
  std::vector<uint8_t> header(std::begin(kMagic), std::end(kMagic));
  const auto version = base::U32ToLittleEndian(kFormatVersion);
  header.insert(header.end(), version.begin(), version.end());
  return header;
}

// The keys of a complete file, or of the valid part of a file whose last key
// was cut short. nullopt when the file is missing, too large or not a keys
// file.
std::optional<Keys> ReadKeys(const base::FilePath& path) {
  const std::optional<int64_t> file_size = base::GetFileSize(path);
  if (!file_size || *file_size > kMaxFileSize) {
    return std::nullopt;
  }
  std::optional<std::vector<uint8_t>> bytes = base::ReadFileToBytes(path);
  if (!bytes || bytes->size() < kHeaderSize) {
    return std::nullopt;
  }
  const std::vector<uint8_t> header = Header();
  base::span<const uint8_t> rest(*bytes);
  if (rest.first(kHeaderSize) != base::span<const uint8_t>(header)) {
    return std::nullopt;
  }
  rest = rest.subspan(kHeaderSize);
  Keys keys;
  while (rest.size() >= sizeof(uint32_t)) {
    const size_t size =
        base::U32FromLittleEndian(rest.first<sizeof(uint32_t)>());
    rest = rest.subspan(sizeof(uint32_t));
    if (size == 0 || size > kMaxKeySize || size > rest.size()) {
      break;
    }
    const base::span<const uint8_t> key = rest.first(size);
    keys.emplace_back(key.begin(), key.end());
    rest = rest.subspan(size);
  }
  return keys;
}

struct State {
  // Written before the sandbox starts, moved out by the first precompilation.
  Keys to_precompile;
  bool precompile_started = false;

  // Taken by the drawing threads: never held during file I/O.
  base::Lock record_lock;
  bool recording GUARDED_BY(record_lock) = false;
  // Keys already in the record file, to write each pipeline once.
  std::set<std::string> recorded GUARDED_BY(record_lock);
  // Writes run here, off the threads that draw.
  scoped_refptr<base::SequencedTaskRunner> writer GUARDED_BY(record_lock);

  base::Lock file_lock;
  base::File record_file GUARDED_BY(file_lock);
};

State& GetState() {
  static base::NoDestructor<State> state;
  return *state;
}

void WriteEntry(std::vector<uint8_t> entry) {
  State& state = GetState();
  base::AutoLock lock(state.file_lock);
  if (state.record_file.IsValid() &&
      !state.record_file.WriteAtCurrentPosAndCheck(entry)) {
    LOG(ERROR) << "Roves: cannot write a Graphite pipeline key, recording "
                  "stops";
    state.record_file.Close();
  }
}

// Graphite calls this from any thread that creates a pipeline.
void OnPipelineCacheOp(
    skgpu::graphite::ContextOptions::PipelineCallbackContext,
    skgpu::graphite::ContextOptions::PipelineCacheOp op,
    const std::string& label,
    uint32_t,
    bool from_precompile,
    sk_sp<SkData> pipeline_data) {
  if (op != skgpu::graphite::ContextOptions::PipelineCacheOp::kAddingPipeline ||
      from_precompile || !pipeline_data || pipeline_data->size() == 0 ||
      pipeline_data->size() > kMaxKeySize) {
    return;
  }
  // SAFETY: SkData owns size() bytes at bytes().
  const base::span<const uint8_t> key = UNSAFE_BUFFERS(
      base::span<const uint8_t>(pipeline_data->bytes(), pipeline_data->size()));
  State& state = GetState();
  base::AutoLock lock(state.record_lock);
  if (!state.recording ||
      !state.recorded.emplace(key.begin(), key.end()).second) {
    return;
  }
  // One write per key, so a killed process leaves at most one partial key,
  // which the next read drops.
  std::vector<uint8_t> entry;
  const auto size = base::U32ToLittleEndian(static_cast<uint32_t>(key.size()));
  entry.insert(entry.end(), size.begin(), size.end());
  entry.insert(entry.end(), key.begin(), key.end());
  if (!state.writer) {
    state.writer = base::ThreadPool::CreateSequencedTaskRunner(
        {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
         base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
  }
  state.writer->PostTask(FROM_HERE,
                         base::BindOnce(&WriteEntry, std::move(entry)));
  VLOG(1) << "Roves: recorded Graphite pipeline " << label;
}

class Progress : public base::RefCountedThreadSafe<Progress> {
 public:
  Progress(size_t tasks, size_t total)
      : tasks_left_(tasks), total_(total), start_(base::TimeTicks::Now()) {}

  void TaskDone(size_t compiled) {
    compiled_ += compiled;
    if (tasks_left_.fetch_sub(1) == 1) {
      LOG(INFO) << "Roves: precompiled " << compiled_.load() << " of "
                << total_ << " Graphite pipelines in "
                << (base::TimeTicks::Now() - start_).InMilliseconds() << " ms";
    }
  }

 private:
  friend class base::RefCountedThreadSafe<Progress>;
  ~Progress() = default;

  std::atomic<size_t> tasks_left_;
  std::atomic<size_t> compiled_{0};
  const size_t total_;
  const base::TimeTicks start_;
};

// Task `index` of `tasks` precompiles every `tasks`-th key from `index`.
void PrecompileShare(
    std::unique_ptr<skgpu::graphite::PrecompileContext> precompile_context,
    scoped_refptr<base::RefCountedData<Keys>> keys,
    size_t index,
    size_t tasks,
    scoped_refptr<Progress> progress) {
  TRACE_EVENT("gpu", "roves::PrecompilePipelineKeys");
  size_t compiled = 0;
  for (size_t i = index; i < keys->data.size(); i += tasks) {
    const Key& key = keys->data[i];
    if (precompile_context->precompile(
            SkData::MakeWithCopy(key.data(), key.size()))) {
      ++compiled;
    }
  }
  progress->TaskDone(compiled);
}

}  // namespace

void PipelineKeysPreSandboxStartup(const base::CommandLine& command_line) {
  TRACE_EVENT("gpu,startup", "roves::PipelineKeysPreSandboxStartup");
  State& state = GetState();

  const base::FilePath precompile_path =
      command_line.GetSwitchValuePath(switches::kRovesPrecompilePipelineKeys);
  if (!precompile_path.empty()) {
    std::optional<Keys> keys = ReadKeys(precompile_path);
    if (keys) {
      state.to_precompile = std::move(*keys);
    } else {
      LOG(ERROR) << "Roves: no Graphite pipeline keys in "
                 << precompile_path.value();
    }
  }

  const base::FilePath record_path =
      command_line.GetSwitchValuePath(switches::kRovesRecordPipelineKeys);
  if (record_path.empty()) {
    return;
  }
  // Rewrite the file with its valid keys, then append the new ones: this drops
  // a key cut short by a killed process. The GPU process opens the file
  // before its sandbox starts, but on Windows it already runs at low
  // integrity, so recording also needs --disable-gpu-sandbox.
  Keys existing = ReadKeys(record_path).value_or(Keys());
  base::File file(record_path,
                  base::File::FLAG_CREATE_ALWAYS | base::File::FLAG_WRITE);
  bool ok = file.IsValid() && file.WriteAtCurrentPosAndCheck(Header());
  for (const Key& key : existing) {
    if (!ok) {
      break;
    }
    const auto size =
        base::U32ToLittleEndian(static_cast<uint32_t>(key.size()));
    ok = file.WriteAtCurrentPosAndCheck(size) &&
         file.WriteAtCurrentPosAndCheck(key);
  }
  if (!ok) {
    LOG(ERROR) << "Roves: cannot record Graphite pipeline keys to "
               << record_path.value() << ": "
               << base::File::ErrorToString(file.error_details());
    return;
  }
  {
    base::AutoLock lock(state.file_lock);
    state.record_file = std::move(file);
  }
  {
    base::AutoLock lock(state.record_lock);
    for (const Key& key : existing) {
      state.recorded.emplace(key.begin(), key.end());
    }
    state.recording = true;
  }
  LOG(INFO) << "Roves: recording Graphite pipeline keys to "
            << record_path.value() << " (" << existing.size()
            << " already recorded)";
}

void ConfigurePipelineKeyRecording(skgpu::graphite::ContextOptions& options) {
  State& state = GetState();
  base::AutoLock lock(state.record_lock);
  if (state.recording) {
    options.fPipelineCachingCallback = &OnPipelineCacheOp;
  }
}

void StartPipelineKeyPrecompilation(GraphiteSharedContext* context) {
  State& state = GetState();
  if (state.precompile_started || state.to_precompile.empty()) {
    return;
  }
  state.precompile_started = true;
  auto keys = base::MakeRefCounted<base::RefCountedData<Keys>>(
      std::move(state.to_precompile));
  const size_t processors =
      static_cast<size_t>(std::max(base::SysInfo::NumberOfProcessors(), 2));
  const size_t tasks = std::min(
      {std::max<size_t>(processors / 2, 1), kMaxPrecompileTasks,
       keys->data.size()});
  auto progress = base::MakeRefCounted<Progress>(tasks, keys->data.size());
  for (size_t index = 0; index < tasks; ++index) {
    // The game is about to draw: precompile now, not when idle.
    base::ThreadPool::PostTask(
        FROM_HERE,
        {base::TaskPriority::USER_VISIBLE, base::MayBlock(),
         base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&PrecompileShare, context->makePrecompileContext(),
                       keys, index, tasks, progress));
  }
}

}  // namespace gpu::roves
