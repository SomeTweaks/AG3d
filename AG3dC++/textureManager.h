#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <iostream>
#include <stdexcept>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

struct TextureResource {
    ID3D12Resource* gpuResource = nullptr;
    ID3D12Resource* uploadResource = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpuHandle{};
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpuHandle{};
    uint32_t srvHeapIndex = 0;
    int width = 0;
    int height = 0;
    bool uploadPending = true;
};

class TextureManager {
public:
    ID3D12Device* device = nullptr;
    ID3D12DescriptorHeap* srvHeap = nullptr;
    UINT srvDescriptorSize = 0;
    uint32_t srvDescriptorCapacity = 256;
    uint32_t currentHeapOffset = 2; // Offset 0 = Viewport, Offset 1 = ImGui Font

    std::unordered_map<std::string, uint32_t> pathToIndex;
    std::vector<TextureResource> textures;

    uint32_t defaultWhiteTextureIndex = 0;

    void Init(ID3D12Device* dev, ID3D12DescriptorHeap* heap,
              uint32_t descriptorCapacity = 256) {
        device = dev;
        srvHeap = heap;
        srvDescriptorCapacity = descriptorCapacity;
        srvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        uint8_t whitePixel[4] = { 255, 255, 255, 255 };
        defaultWhiteTextureIndex = CreateTextureFromRaw("Engine_Default_White", whitePixel, 1, 1, 4);
    }

    uint32_t LoadTexture(const std::string& filePath) {
        uint32_t textureIndex = defaultWhiteTextureIndex;
        std::string error;
        if (!TryLoadTexture(filePath, textureIndex, error)) {
            std::cerr << "[AG3D] " << error << std::endl;
            return defaultWhiteTextureIndex;
        }
        return textureIndex;
    }

    bool TryLoadTexture(const std::string& filePath, uint32_t& textureIndex,
                        std::string& error) {
        if (filePath.empty()) {
            error = "Texture path is empty";
            return false;
        }
        if (pathToIndex.find(filePath) != pathToIndex.end()) {
            textureIndex = pathToIndex[filePath];
            error.clear();
            return true;
        }

        int w = 0;
        int h = 0;
        int channels = 0;
        stbi_set_flip_vertically_on_load(false);
        unsigned char* data = stbi_load(filePath.c_str(), &w, &h, &channels, 4);
        if (!data) {
            error = "Could not load texture '" + filePath + "': " +
                    (stbi_failure_reason() ? stbi_failure_reason() : "unknown image error");
            return false;
        }
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
            stbi_image_free(data);
            error = "Texture dimensions are invalid or exceed 16384 x 16384: " +
                    filePath;
            return false;
        }
        try {
            textureIndex = CreateTextureFromRaw(filePath, data, w, h, 4);
        } catch (const std::exception& exception) {
            stbi_image_free(data);
            error = "Could not create texture '" + filePath + "': " + exception.what();
            return false;
        }
        stbi_image_free(data);
        pathToIndex[filePath] = textureIndex;
        error.clear();
        return true;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpuHandle(uint32_t textureIndex) const {
        if (textureIndex >= textures.size()) {
            textureIndex = defaultWhiteTextureIndex;
        }
        if (textureIndex >= textures.size()) {
            return D3D12_GPU_DESCRIPTOR_HANDLE{};
        }
        return textures[textureIndex].srvGpuHandle;
    }

    void CommitPendingUploads(ID3D12GraphicsCommandList* cmdList) {
        for (uint32_t i = 0; i < textures.size(); ++i) {
            if (textures[i].uploadPending) {
                CommitUploadCommands(cmdList, i);
            }
        }
    }

    uint32_t CreateTextureFromRaw(const std::string& tag, const uint8_t* rawPixels, int width, int height, int channels) {
        if (!device || !srvHeap || !rawPixels || width <= 0 || height <= 0 ||
            channels != 4) {
            throw std::invalid_argument("Texture creation requires an initialized device and RGBA pixels");
        }
        if (currentHeapOffset >= srvDescriptorCapacity) {
            throw std::runtime_error("AG3D texture descriptor heap is full");
        }
        TextureResource tex;
        tex.width = width;
        tex.height = height;
        tex.srvHeapIndex = currentHeapOffset++;

        D3D12_HEAP_PROPERTIES defHeap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC rDesc{};
        rDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rDesc.Width = width;
        rDesc.Height = height;
        rDesc.DepthOrArraySize = 1;
        rDesc.MipLevels = 1;
        rDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        rDesc.SampleDesc.Count = 1;
        rDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

        HRESULT result = device->CreateCommittedResource(&defHeap, D3D12_HEAP_FLAG_NONE, &rDesc,
                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                        IID_PPV_ARGS(&tex.gpuResource));
        if (FAILED(result)) {
            throw std::runtime_error("D3D12 texture allocation failed");
        }

        const UINT rowPitch = (width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        const UINT64 uploadBufferSize = (UINT64)rowPitch * height;

        D3D12_HEAP_PROPERTIES upHeap{D3D12_HEAP_TYPE_UPLOAD};
        D3D12_RESOURCE_DESC bDesc{};
        bDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bDesc.Width = uploadBufferSize;
        bDesc.Height = 1;
        bDesc.DepthOrArraySize = 1;
        bDesc.MipLevels = 1;
        bDesc.SampleDesc.Count = 1;
        bDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        result = device->CreateCommittedResource(&upHeap, D3D12_HEAP_FLAG_NONE, &bDesc,
                                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                        IID_PPV_ARGS(&tex.uploadResource));
        if (FAILED(result)) {
            tex.gpuResource->Release();
            throw std::runtime_error("D3D12 texture upload allocation failed");
        }

        uint8_t* pMappedData = nullptr;
        result = tex.uploadResource->Map(0, nullptr, (void**)&pMappedData);
        if (FAILED(result)) {
            tex.uploadResource->Release();
            tex.gpuResource->Release();
            throw std::runtime_error("D3D12 texture upload mapping failed");
        }
        for (int y = 0; y < height; ++y) {
            memcpy(pMappedData + y * rowPitch, rawPixels + y * width * 4, width * 4);
        }
        tex.uploadResource->Unmap(0, nullptr);

        D3D12_CPU_DESCRIPTOR_HANDLE cpuStart = srvHeap->GetCPUDescriptorHandleForHeapStart();
        D3D12_GPU_DESCRIPTOR_HANDLE gpuStart = srvHeap->GetGPUDescriptorHandleForHeapStart();

        tex.srvCpuHandle.ptr = cpuStart.ptr + (SIZE_T)tex.srvHeapIndex * srvDescriptorSize;
        tex.srvGpuHandle.ptr = gpuStart.ptr + (UINT64)tex.srvHeapIndex * srvDescriptorSize;

        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;

        device->CreateShaderResourceView(tex.gpuResource, &srvDesc, tex.srvCpuHandle);

        uint32_t idx = (uint32_t)textures.size();
        textures.push_back(tex);
        return idx;
    }

    void CommitUploadCommands(ID3D12GraphicsCommandList* cmdList, uint32_t texIdx) {
        if (texIdx >= textures.size()) return;
        TextureResource& tex = textures[texIdx];
        if (!tex.uploadPending) return;
        const UINT rowPitch = (tex.width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);

        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = tex.gpuResource;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;

        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = tex.uploadResource;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)tex.width, (UINT)tex.height, 1, rowPitch};

        cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = tex.gpuResource;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList->ResourceBarrier(1, &barrier);
        tex.uploadPending = false;
    }
};