// Compile Stereo 3D DirectX pixel shaders without requiring a GPU runtime.
#include <cstdio>
#include <d3dcompiler.h>
#include <filesystem>

namespace {
  bool compile_ps(const std::filesystem::path &path) {
    ID3DBlob *code = nullptr;
    ID3DBlob *errors = nullptr;
    const auto result = D3DCompileFromFile(
      path.c_str(),
      nullptr,
      D3D_COMPILE_STANDARD_FILE_INCLUDE,
      "main_ps",
      "ps_5_0",
      D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
      0,
      &code,
      &errors
    );
    if (FAILED(result)) {
      std::fprintf(stderr, "Stereo3D shader failed (%s): 0x%08lx\n", path.string().c_str(), static_cast<unsigned long>(result));
      if (errors) {
        std::fwrite(errors->GetBufferPointer(), 1, errors->GetBufferSize(), stderr);
      }
    }
    if (code) {
      code->Release();
    }
    if (errors) {
      errors->Release();
    }
    return SUCCEEDED(result);
  }
}  // namespace

int main() {
  if (!compile_ps(std::filesystem::path(STEREO3D_TEST_DOWNSCALE_SHADER_PATH))) {
    return 1;
  }
  if (!compile_ps(std::filesystem::path(STEREO3D_TEST_COMPOSE_SHADER_PATH))) {
    return 1;
  }
  std::puts("All Stereo3D DirectX pixel shaders compiled");
  return 0;
}
