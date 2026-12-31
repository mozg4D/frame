#include "render/shader_source.hpp"

#if defined(FRAME_TEST_SHADERS)
#include <fstream>
#else
#include "gpu/embedded_bundle.hpp"
#endif

#include <cstdio>
#include <cstdlib>

namespace frame::gpu {

// The editor and exported players always use the DXIL paired with their own
// renderer. Only the unbundled hardware test executable loads loose binaries.
std::vector<u8> Dx12Context::loadShaderBinary(const std::filesystem::path& path) {
#if defined(FRAME_TEST_SHADERS)
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = f.tellg();
    if (size > 0) {
        std::vector<u8> bytes(static_cast<size_t>(size));
        if (f.seekg(0).read(reinterpret_cast<char*>(bytes.data()), size)) return bytes;
    }
    std::fprintf(stderr, "[DX12] Cannot read test shader %ls\n", path.c_str());
#else
    const std::string key = "shaders/" + path.filename().string();
    std::vector<u8> bytes;
    if (readEmbeddedFile(key, bytes) && !bytes.empty()) return bytes;
    std::fprintf(stderr, "[DX12] Missing or invalid embedded shader %s\n", key.c_str());
#endif
    std::abort();
}

} // namespace frame::gpu

namespace frame::render {

gpu::ComPtr<ID3D12PipelineState> makeComputePso(gpu::Dx12Context& ctx, const std::filesystem::path& path,
                                               const wchar_t* debugName, ID3D12RootSignature* rootSignature) {
    const auto code = gpu::Dx12Context::loadShaderBinary(path);
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = rootSignature ? rootSignature : ctx.globalRootSignature();
    desc.CS = {code.data(), code.size()};
    gpu::ComPtr<ID3D12PipelineState> pso;
    DX_CHECK(ctx.device()->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
    pso->SetName(debugName);
    return pso;
}

} // namespace frame::render
