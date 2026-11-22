// Measure cold renderer initialization and exercise every lazily created aperture shader.
#include "D3DTestSupport.h"
#include "rendering/RenderDevice.h"
#include "windows/TextureAperture.h"
#include <chrono>

namespace
{
// Report first-use CPU time separately from software device creation and rendering tests.
void CheckColdInitialization()
{
    test::SoftwareDevice fixture;
    ws::Config settings;
    ws::RenderDevice renderer;
    const auto start = std::chrono::steady_clock::now();
    test::Require(renderer.Initialize(fixture.device.Get(), settings), "renderer initialization failed");
    ComPtr<ID3D11ComputeShader> features, material;
    test::CheckD3D(ws::CreateApertureFeatureShader(fixture.device.Get(), &features));
    test::CheckD3D(ws::CreateApertureMaterialShader(fixture.device.Get(), &material));
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    std::cout << "Cold interior shaders: " << elapsed.count() << " ms\n";
}
} // namespace

// Exercise the complete production shader-creation path in a fresh process.
int main()
{
    return test::Run({{"cold interior shader initialization", CheckColdInitialization}});
}
