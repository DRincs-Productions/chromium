// Copyright 2026 The Roves Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef GPU_COMMAND_BUFFER_SERVICE_ROVES_PIPELINE_KEYS_H_
#define GPU_COMMAND_BUFFER_SERVICE_ROVES_PIPELINE_KEYS_H_

#include "gpu/gpu_gles2_export.h"

namespace base {
class CommandLine;
}  // namespace base

namespace skgpu::graphite {
struct ContextOptions;
}  // namespace skgpu::graphite

namespace gpu {

class GraphiteSharedContext;

// Roves: Graphite pipeline keys recorded while a game runs, then precompiled
// on a later launch so the first use of a screen does not wait for its
// pipelines (ROVES_CHANGES.md, "Graphite pipeline keys"). Uses Skia's public
// API only: ContextOptions::fPipelineCachingCallback to record and
// PrecompileContext::precompile() to replay.
namespace roves {

// Reads the keys named by --roves-precompile-pipeline-keys and the paint cases
// named by --roves-precompile-paints (a JSON description of paints, draw types
// and render passes for skgpu::graphite::Precompile, the API Chromium's
// graphite_precompile.cc uses), and opens the file named by
// --roves-record-pipeline-keys. Both switches may name the same file: then each
// launch precompiles what the earlier ones drew. Called once in the GPU process
// before its sandbox starts (a sandboxed GPU process cannot open files), or in
// the browser process with --in-process-gpu. Without the switches it does
// nothing.
GPU_GLES2_EXPORT void PipelineKeysPreSandboxStartup(
    const base::CommandLine& command_line);

// When recording, makes Graphite hand every new serializable pipeline key to
// the record file. Does nothing otherwise.
GPU_GLES2_EXPORT void ConfigurePipelineKeyRecording(
    skgpu::graphite::ContextOptions& options);

// Precompiles the keys and paint cases read at startup on background threads.
// Only the first call with something to precompile does anything.
GPU_GLES2_EXPORT void StartPipelineKeyPrecompilation(
    GraphiteSharedContext* context);

}  // namespace roves
}  // namespace gpu

#endif  // GPU_COMMAND_BUFFER_SERVICE_ROVES_PIPELINE_KEYS_H_
