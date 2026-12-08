#include "ModelHierarchy.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

void Require(bool condition)
{
    if (!condition) {
        std::abort();
    }
}

}

int main()
{
    constexpr uint32_t width = 1000;
    constexpr uint32_t height = 500;
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_million_triangle_test.obj";

    {
        std::ofstream file(path);
        Require(file.is_open());
        for (uint32_t z = 0; z <= height; ++z) {
            for (uint32_t x = 0; x <= width; ++x) {
                file << "v " << x << " 0 " << z << '\n';
            }
        }
        const uint32_t row = width + 1;
        for (uint32_t z = 0; z < height; ++z) {
            for (uint32_t x = 0; x < width; ++x) {
                const uint32_t a = z * row + x + 1;
                const uint32_t b = a + 1;
                const uint32_t c = a + row;
                const uint32_t d = c + 1;
                file << "f " << a << ' ' << c << ' ' << b << '\n'
                     << "f " << b << ' ' << c << ' ' << d << '\n';
            }
        }
        Require(file.good());
    }

    IDXGIFactory4* factory = nullptr;
    Require(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    IDXGIAdapter* adapter = nullptr;
    Require(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
    ID3D12Device* device = nullptr;
    Require(SUCCEEDED(D3D12CreateDevice(
        adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));

    ModelHierarchy model;
    Require(model.LoadFromFile(device, path.string()));
    Require(model.subMeshes.size() == 1);
    Require(model.subMeshes.front().vertexCount == (width + 1) * (height + 1));
    Require(model.subMeshes.front().indexCount == width * height * 6);

    const std::filesystem::path invalidPath = path.string() + ".invalid";
    {
        std::ofstream invalidFile(invalidPath);
        Require(invalidFile.is_open());
        invalidFile << "v 0 0 0\nf 1 2 3\n";
        Require(invalidFile.good());
    }
    Require(!model.LoadFromFile(device, invalidPath.string()));
    Require(model.subMeshes.size() == 1);
    Require(model.subMeshes.front().indexCount == width * height * 6);

    model.Release();
    device->Release();
    adapter->Release();
    factory->Release();
    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    Require(!removeError);
    std::filesystem::remove(invalidPath, removeError);
    Require(!removeError);
}
