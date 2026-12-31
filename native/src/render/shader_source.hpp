#pragma once

#include "gpu/dx12_context.hpp"

namespace frame::render {

gpu::ComPtr<ID3D12PipelineState> makeComputePso(gpu::Dx12Context& ctx, const std::filesystem::path& path,
                                               const wchar_t* debugName, ID3D12RootSignature* rootSignature = nullptr);

} // namespace frame::render
