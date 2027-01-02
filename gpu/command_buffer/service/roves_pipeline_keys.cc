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
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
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
#include "base/values.h"
#include "gpu/command_buffer/service/gpu_switches.h"
#include "gpu/command_buffer/service/graphite_shared_context.h"
#include "third_party/skia/include/core/SkBlendMode.h"
#include "third_party/skia/include/core/SkColorType.h"
#include "third_party/skia/include/core/SkData.h"
#include "third_party/skia/include/gpu/graphite/ContextOptions.h"
#include "third_party/skia/include/gpu/graphite/PrecompileContext.h"
#include "third_party/skia/include/gpu/graphite/precompile/PaintOptions.h"
#include "third_party/skia/include/gpu/graphite/precompile/Precompile.h"
#include "third_party/skia/include/gpu/graphite/precompile/PrecompileColorFilter.h"
#include "third_party/skia/include/gpu/graphite/precompile/PrecompileImageFilter.h"
#include "third_party/skia/include/gpu/graphite/precompile/PrecompileMaskFilter.h"
#include "third_party/skia/include/gpu/graphite/precompile/PrecompileShader.h"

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
// The keys wait for the first screen, which draws with pipelines of its own:
// compiled beside it they delayed its first paint by up to 400 ms.
constexpr base::TimeDelta kKeysDelay = base::Seconds(2);

using Key = std::vector<uint8_t>;
using Keys = std::vector<Key>;

using skgpu::graphite::DrawTypeFlags;
using skgpu::graphite::PaintOptions;
using skgpu::graphite::RenderPassProperties;

// One entry of a paints file: Skia's combinatorial precompilation
// (skgpu::graphite::Precompile, as Chromium's graphite_precompile.cc uses it)
// of a paint for some draw types and render passes.
struct PaintCase {
  PaintOptions paint;
  uint16_t draw_types = DrawTypeFlags::kNone;
  // Also precompile the variants drawn inside an analytic (rounded) clip.
  bool clip = false;
  std::vector<RenderPassProperties> passes;
};
using PaintCases = std::vector<PaintCase>;

constexpr int64_t kMaxPaintsFileSize = 1024 * 1024;
constexpr int kPaintsFormatVersion = 1;

std::optional<SkBlendMode> BlendModeNamed(std::string_view name) {
  for (int i = 0; i < kSkBlendModeCount; ++i) {
    const auto mode = static_cast<SkBlendMode>(i);
    if (name == SkBlendMode_Name(mode)) {
      return mode;
    }
  }
  return std::nullopt;
}

std::optional<uint16_t> DrawTypeNamed(std::string_view name) {
  static constexpr struct {
    std::string_view name;
    uint16_t flags;
  } kDrawTypes[] = {
      {"bitmap_text_mask", DrawTypeFlags::kBitmapText_Mask},
      {"bitmap_text_color", DrawTypeFlags::kBitmapText_Color},
      {"sdf_text", DrawTypeFlags::kSDFText},
      {"circular_arc", DrawTypeFlags::kCircularArc},
      {"analytic_rrect", DrawTypeFlags::kAnalyticRRect},
      {"per_edge_aa_quad", DrawTypeFlags::kPerEdgeAAQuad},
      {"non_aa_fill_rect", DrawTypeFlags::kNonAAFillRect},
      {"non_simple_shape", DrawTypeFlags::kNonSimpleShape},
      {"drop_shadows", DrawTypeFlags::kDropShadows},
  };
  for (const auto& type : kDrawTypes) {
    if (type.name == name) {
      return type.flags;
    }
  }
  return std::nullopt;
}

// "<color>_<depth>[_msaa]": color bgra, rgba or a8; depth d (depth) or ds
// (depth and stencil). Example: "bgra_ds_msaa".
std::optional<RenderPassProperties> RenderPassNamed(std::string_view name) {
  static constexpr struct {
    std::string_view name;
    SkColorType color;
  } kColors[] = {{"bgra", kBGRA_8888_SkColorType},
                 {"rgba", kRGBA_8888_SkColorType},
                 {"a8", kAlpha_8_SkColorType}};
  static constexpr struct {
    std::string_view name;
    skgpu::graphite::DepthStencilFlags flags;
  } kDepths[] = {{"d", skgpu::graphite::DepthStencilFlags::kDepth},
                 {"ds", skgpu::graphite::DepthStencilFlags::kDepthStencil}};
  for (const auto& color : kColors) {
    for (const auto& depth : kDepths) {
      for (const bool msaa : {false, true}) {
        std::string candidate = std::string(color.name) + "_" +
                                std::string(depth.name) +
                                (msaa ? "_msaa" : "");
        if (candidate == name) {
          return RenderPassProperties{depth.flags, color.color,
                                      /*fDstCS=*/nullptr, msaa};
        }
      }
    }
  }
  return std::nullopt;
}

// The paint of a case: "solid" (the paint color), "image", "linear_gradient"
// or "radial_gradient", optionally with "color_filter" ("blend" or "matrix"),
// "image_filter" ("blur") and "mask_filter" ("blur").
std::optional<PaintOptions> PaintNamed(const base::DictValue& entry) {
  PaintOptions paint;
  const std::string* shader = entry.FindString("paint");
  if (!shader) {
    return std::nullopt;
  }
  if (*shader == "image") {
    paint.setShaders({skgpu::graphite::PrecompileShaders::Image(
        skgpu::graphite::PrecompileShaders::ImageShaderFlags::kExcludeCubic)});
  } else if (*shader == "linear_gradient") {
    paint.setShaders({skgpu::graphite::PrecompileShaders::LinearGradient()});
  } else if (*shader == "radial_gradient") {
    paint.setShaders({skgpu::graphite::PrecompileShaders::RadialGradient()});
  } else if (*shader != "solid") {
    return std::nullopt;
  }
  if (const std::string* filter = entry.FindString("color_filter")) {
    if (*filter == "blend") {
      paint.setColorFilters({skgpu::graphite::PrecompileColorFilters::Blend(
          {SkBlendMode::kSrcOver})});
    } else if (*filter == "matrix") {
      paint.setColorFilters(
          {skgpu::graphite::PrecompileColorFilters::Matrix()});
    } else {
      return std::nullopt;
    }
  }
  if (const std::string* filter = entry.FindString("image_filter")) {
    if (*filter != "blur") {
      return std::nullopt;
    }
    paint.setImageFilters(
        {skgpu::graphite::PrecompileImageFilters::Blur(nullptr)});
  }
  if (const std::string* filter = entry.FindString("mask_filter")) {
    if (*filter != "blur") {
      return std::nullopt;
    }
    paint.setMaskFilters({skgpu::graphite::PrecompileMaskFilters::Blur()});
  }
  return paint;
}

// A paints file: {"format": 1, "cases": [{"paint": "solid", "blend":
// ["SrcOver"], "draw": ["analytic_rrect"], "clip": true, "pass":
// ["bgra_ds_msaa"]}, ...]}. A case with an unknown name is skipped and logged;
// the others still run.
std::optional<PaintCases> ReadPaints(const base::FilePath& path) {
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(path, &text, kMaxPaintsFileSize)) {
    return std::nullopt;
  }
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!root || root->FindInt("format") != kPaintsFormatVersion) {
    return std::nullopt;
  }
  const base::ListValue* cases = root->FindList("cases");
  if (!cases) {
    return std::nullopt;
  }
  PaintCases result;
  size_t skipped = 0;
  for (const base::Value& value : *cases) {
    const base::DictValue* entry = value.GetIfDict();
    std::optional<PaintOptions> paint =
        entry ? PaintNamed(*entry) : std::nullopt;
    if (!paint) {
      ++skipped;
      continue;
    }
    PaintCase paint_case{.paint = std::move(*paint)};
    bool valid = true;
    if (const base::ListValue* blends = entry->FindList("blend")) {
      std::vector<SkBlendMode> modes;
      for (const base::Value& blend : *blends) {
        std::optional<SkBlendMode> mode =
            blend.is_string() ? BlendModeNamed(blend.GetString())
                              : std::nullopt;
        valid = valid && mode.has_value();
        if (mode) {
          modes.push_back(*mode);
        }
      }
      paint_case.paint.setBlendModes(modes);
    }
    if (const base::ListValue* draws = entry->FindList("draw")) {
      for (const base::Value& draw : *draws) {
        std::optional<uint16_t> flags =
            draw.is_string() ? DrawTypeNamed(draw.GetString()) : std::nullopt;
        valid = valid && flags.has_value();
        paint_case.draw_types |= flags.value_or(0);
      }
    }
    paint_case.clip = entry->FindBool("clip").value_or(false);
    if (const base::ListValue* passes = entry->FindList("pass")) {
      for (const base::Value& pass : *passes) {
        std::optional<RenderPassProperties> properties =
            pass.is_string() ? RenderPassNamed(pass.GetString())
                             : std::nullopt;
        valid = valid && properties.has_value();
        if (properties) {
          paint_case.passes.push_back(*properties);
        }
      }
    }
    if (!valid || paint_case.draw_types == DrawTypeFlags::kNone ||
        paint_case.passes.empty()) {
      ++skipped;
      continue;
    }
    result.push_back(std::move(paint_case));
  }
  if (skipped) {
    LOG(WARNING) << "Roves: skipped " << skipped
                 << " unknown paint cases in " << path.value();
  }
  return result;
}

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
  PaintCases paints_to_precompile;
  bool precompile_started = false;

  // Taken by the drawing threads: never held during file I/O.
  base::Lock record_lock;
  bool recording GUARDED_BY(record_lock) = false;
  // The keys to precompile come from the record file itself.
  bool same_file GUARDED_BY(record_lock) = false;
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

void ReplaceFile(std::vector<uint8_t> contents) {
  State& state = GetState();
  base::AutoLock lock(state.file_lock);
  if (state.record_file.IsValid() &&
      (!state.record_file.SetLength(0) ||
       state.record_file.Seek(base::File::FROM_BEGIN, 0) != 0 ||
       !state.record_file.WriteAtCurrentPosAndCheck(contents))) {
    LOG(ERROR) << "Roves: cannot rewrite the Graphite pipeline keys, "
                  "recording stops";
    state.record_file.Close();
  }
}

template <typename T>
void AppendEntry(const T& key, std::vector<uint8_t>& out) {
  const auto size = base::U32ToLittleEndian(static_cast<uint32_t>(key.size()));
  out.insert(out.end(), size.begin(), size.end());
  out.insert(out.end(), key.begin(), key.end());
}

void PostWrite(State& state, base::OnceClosure write)
    EXCLUSIVE_LOCKS_REQUIRED(state.record_lock) {
  if (!state.writer) {
    state.writer = base::ThreadPool::CreateSequencedTaskRunner(
        {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
         base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
  }
  state.writer->PostTask(FROM_HERE, std::move(write));
}

// Appends a key to the record file, once. Called from any thread.
bool RecordKey(base::span<const uint8_t> key) {
  State& state = GetState();
  base::AutoLock lock(state.record_lock);
  if (!state.recording ||
      !state.recorded.emplace(key.begin(), key.end()).second) {
    return false;
  }
  // One write per key, so a killed process leaves at most one partial key,
  // which the next read drops.
  std::vector<uint8_t> entry;
  AppendEntry(key, entry);
  PostWrite(state, base::BindOnce(&WriteEntry, std::move(entry)));
  return true;
}

// Before `keys` are precompiled: when they come from the record file, takes
// them out of it. Each one is recorded again once it compiled, so keys of
// another Skia version go away, and a key that crashed the process is not
// there at the next start.
void TakeKeysOutOfFile(const Keys& keys) {
  State& state = GetState();
  base::AutoLock lock(state.record_lock);
  if (!state.recording || !state.same_file) {
    return;
  }
  for (const Key& key : keys) {
    state.recorded.erase(std::string(key.begin(), key.end()));
  }
  std::vector<uint8_t> contents = Header();
  for (const std::string& key : state.recorded) {
    AppendEntry(key, contents);
  }
  PostWrite(state, base::BindOnce(&ReplaceFile, std::move(contents)));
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
  if (RecordKey(key)) {
    VLOG(1) << "Roves: recorded Graphite pipeline " << label;
  }
}

class Progress : public base::RefCountedThreadSafe<Progress> {
 public:
  Progress(size_t tasks, size_t total, const char* what)
      : tasks_left_(tasks),
        total_(total),
        what_(what),
        start_(base::TimeTicks::Now()) {}

  void TaskDone(size_t compiled) {
    compiled_ += compiled;
    if (tasks_left_.fetch_sub(1) == 1) {
      LOG(INFO) << "Roves: precompiled " << compiled_.load() << " of "
                << total_ << " " << what_ << " in "
                << (base::TimeTicks::Now() - start_).InMilliseconds() << " ms";
    }
  }

 private:
  friend class base::RefCountedThreadSafe<Progress>;
  ~Progress() = default;

  std::atomic<size_t> tasks_left_;
  std::atomic<size_t> compiled_{0};
  const size_t total_;
  const char* const what_;
  const base::TimeTicks start_;
};

// Task `index` of `tasks` precompiles every `tasks`-th paint case from
// `index`, with and (when the case asks for it) inside an analytic clip.
void PrecompilePaintShare(
    std::unique_ptr<skgpu::graphite::PrecompileContext> precompile_context,
    scoped_refptr<base::RefCountedData<PaintCases>> cases,
    size_t index,
    size_t tasks,
    scoped_refptr<Progress> progress) {
  TRACE_EVENT("gpu", "roves::PrecompilePaints");
  size_t compiled = 0;
  for (size_t i = index; i < cases->data.size(); i += tasks) {
    const PaintCase& paint_case = cases->data[i];
    skgpu::graphite::Precompile(
        precompile_context.get(), paint_case.paint,
        static_cast<DrawTypeFlags>(paint_case.draw_types),
        paint_case.passes);
    if (paint_case.clip) {
      skgpu::graphite::Precompile(
          precompile_context.get(), paint_case.paint,
          static_cast<DrawTypeFlags>(paint_case.draw_types |
                                     DrawTypeFlags::kAnalyticClip),
          paint_case.passes);
    }
    ++compiled;
  }
  progress->TaskDone(compiled);
}

void PrecompileKeys(
    std::unique_ptr<skgpu::graphite::PrecompileContext> precompile_context,
    scoped_refptr<base::RefCountedData<Keys>> keys) {
  TRACE_EVENT("gpu", "roves::PrecompilePipelineKeys");
  auto progress = base::MakeRefCounted<Progress>(1, keys->data.size(),
                                                 "Graphite pipelines");
  TakeKeysOutOfFile(keys->data);
  size_t compiled = 0;
  for (const Key& key : keys->data) {
    if (precompile_context->precompile(
            SkData::MakeWithCopy(key.data(), key.size()))) {
      ++compiled;
      // Same file for both switches: keep the key for the next launch.
      RecordKey(key);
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
    } else if (base::PathExists(precompile_path)) {
      LOG(ERROR) << "Roves: no Graphite pipeline keys in "
                 << precompile_path.value();
    }
  }

  const base::FilePath paints_path =
      command_line.GetSwitchValuePath(switches::kRovesPrecompilePaints);
  if (!paints_path.empty()) {
    std::optional<PaintCases> cases = ReadPaints(paints_path);
    if (cases) {
      state.paints_to_precompile = std::move(*cases);
    } else {
      LOG(ERROR) << "Roves: no paint cases in " << paints_path.value();
    }
  }

  const base::FilePath record_path =
      command_line.GetSwitchValuePath(switches::kRovesRecordPipelineKeys);
  if (record_path.empty()) {
    return;
  }
  // Rewrite the file with its valid keys, then append the new ones: this drops
  // a key cut short by a killed process. On Windows the GPU process already
  // runs at low integrity here, so the browser allows this one file in the
  // sandbox policy (content/browser/gpu/gpu_process_host.cc).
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
    state.same_file = record_path == precompile_path;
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
  if (state.precompile_started ||
      (state.to_precompile.empty() && state.paints_to_precompile.empty())) {
    return;
  }
  state.precompile_started = true;
  const size_t processors =
      static_cast<size_t>(std::max(base::SysInfo::NumberOfProcessors(), 2));
  const size_t max_tasks =
      std::min(std::max<size_t>(processors / 2, 1), kMaxPrecompileTasks);
  // The game is about to draw: precompile the paints now, not when idle.
  const base::TaskTraits traits = {base::TaskPriority::USER_VISIBLE,
                                   base::MayBlock(),
                                   base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN};
  if (!state.to_precompile.empty()) {
    auto keys = base::MakeRefCounted<base::RefCountedData<Keys>>(
        std::move(state.to_precompile));
    // One task: the game is already drawing.
    base::ThreadPool::PostDelayedTask(
        FROM_HERE, traits,
        base::BindOnce(&PrecompileKeys, context->makePrecompileContext(),
                       keys),
        kKeysDelay);
  }
  if (!state.paints_to_precompile.empty()) {
    auto cases = base::MakeRefCounted<base::RefCountedData<PaintCases>>(
        std::move(state.paints_to_precompile));
    const size_t tasks = std::min(max_tasks, cases->data.size());
    auto progress = base::MakeRefCounted<Progress>(
        tasks, cases->data.size(), "paint cases");
    for (size_t index = 0; index < tasks; ++index) {
      base::ThreadPool::PostTask(
          FROM_HERE, traits,
          base::BindOnce(&PrecompilePaintShare,
                         context->makePrecompileContext(), cases, index, tasks,
                         progress));
    }
  }
}

}  // namespace gpu::roves
