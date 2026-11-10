#include "PCH.h"
#include "skyrim/Renderer.h"

#include <iostream>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

void Require(bool valid, const char* reason)
{
    if (!valid) throw std::runtime_error(reason);
}

int main()
{
    try {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
            nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
        Require(SUCCEEDED(hr), "D3D11 device creation failed");
        Skyrim::Renderer renderer;
        auto frame = std::make_shared<VideoFrame>();
        frame->width = 13;
        frame->height = 7;
        frame->rowPitch = 64; // Deliberately padded, not width * 4.
        frame->serial = 1;
        frame->pixels.resize(frame->rowPitch * frame->height, 0xCC);
        for (unsigned y = 0; y < frame->height; ++y) {
            for (unsigned x = 0; x < frame->width; ++x) {
                const auto p = y * frame->rowPitch + x * 4;
                frame->pixels[p] = 20;
                frame->pixels[p + 1] = 60;
                frame->pixels[p + 2] = 200;
                frame->pixels[p + 3] = 0; // Video alpha must not hide the image.
            }
        }
        for (unsigned iteration = 0; iteration < 2; ++iteration) {
            Require(renderer.Initialize(device.Get(), context.Get()), "Renderer initialization failed");
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = iteration ? 101 : 63;
            desc.Height = iteration ? 57 : 37;
            desc.ArraySize = desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            ComPtr<ID3D11Texture2D> target;
            ComPtr<ID3D11RenderTargetView> view;
            Require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)), "Target allocation failed");
            Require(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &view)), "RTV allocation failed");
            context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
            const FLOAT black[4]{};
            context->ClearRenderTargetView(view.Get(), black);
            const D3D11_VIEWPORT originalViewport{3, 5, 15, 17, 0.1F, 0.9F};
            context->RSSetViewports(1, &originalViewport);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
            std::uint32_t width{}, height{};
            Require(renderer.TargetSize(width, height) && width == desc.Width && height == desc.Height,
                    "Target dimensions were not detected");
            Require(renderer.Draw(frame, {}, width, height), "Video draw failed");
            D3D11_PRIMITIVE_TOPOLOGY topology{};
            context->IAGetPrimitiveTopology(&topology);
            Require(topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, "Topology was not restored");
            D3D11_VIEWPORT viewport{};
            UINT count = 1;
            context->RSGetViewports(&count, &viewport);
            Require(count == 1 && std::memcmp(&viewport, &originalViewport, sizeof(viewport)) == 0,
                    "Viewport was not restored");
            ComPtr<ID3D11RenderTargetView> bound;
            context->OMGetRenderTargets(1, &bound, nullptr);
            Require(bound.Get() == view.Get(), "Render target changed");
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.Usage = D3D11_USAGE_STAGING;
            ComPtr<ID3D11Texture2D> readback;
            Require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &readback)), "Readback allocation failed");
            context->CopyResource(readback.Get(), target.Get());
            D3D11_MAPPED_SUBRESOURCE map{};
            Require(SUCCEEDED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &map)), "Readback map failed");
            bool pixelsCorrect = true;
            for (unsigned y = 0; y < height; ++y) {
                const auto* row = static_cast<const unsigned char*>(map.pData) + std::size_t(y) * map.RowPitch;
                for (unsigned x = 0; x < width; ++x)
                    pixelsCorrect &= row[x*4] == 20 && row[x*4+1] == 60 && row[x*4+2] == 200 && row[x*4+3] == 255;
            }
            context->Unmap(readback.Get(), 0);
            Require(pixelsCorrect, "BGRA, alpha, padding, or fullscreen coverage is wrong");
            {   // DrawTo: draws into an explicit target (a swap-chain back buffer) and restores the bound one.
                D3D11_TEXTURE2D_DESC otherDesc = desc;
                otherDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
                otherDesc.CPUAccessFlags = 0;
                otherDesc.Usage = D3D11_USAGE_DEFAULT;
                ComPtr<ID3D11Texture2D> other, otherReadback;
                ComPtr<ID3D11RenderTargetView> otherView;
                Require(SUCCEEDED(device->CreateTexture2D(&otherDesc, nullptr, &other)), "DrawTo target allocation failed");
                Require(SUCCEEDED(device->CreateRenderTargetView(other.Get(), nullptr, &otherView)), "DrawTo RTV failed");
                context->ClearRenderTargetView(otherView.Get(), black);
                Require(renderer.DrawTo(otherView.Get(), frame, {}, width, height), "DrawTo failed");
                ComPtr<ID3D11RenderTargetView> afterwards;
                context->OMGetRenderTargets(1, &afterwards, nullptr);
                Require(afterwards.Get() == view.Get(), "DrawTo did not restore the bound render target");
                otherDesc.BindFlags = 0;
                otherDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                otherDesc.Usage = D3D11_USAGE_STAGING;
                Require(SUCCEEDED(device->CreateTexture2D(&otherDesc, nullptr, &otherReadback)), "DrawTo readback allocation failed");
                context->CopyResource(otherReadback.Get(), other.Get());
                D3D11_MAPPED_SUBRESOURCE otherMap{};
                Require(SUCCEEDED(context->Map(otherReadback.Get(), 0, D3D11_MAP_READ, 0, &otherMap)), "DrawTo map failed");
                const auto* pixel = static_cast<const unsigned char*>(otherMap.pData);
                const bool drawnToOther = pixel[0] == 20 && pixel[1] == 60 && pixel[2] == 200;
                context->Unmap(otherReadback.Get(), 0);
                Require(drawnToOther, "DrawTo did not draw into the requested target");
            }
            Require(renderer.Draw(nullptr, L"MMVP smoke test\nControls card", width, height), "Help draw failed");
            renderer.Clear();
            Require(!renderer.TargetSize(width, height), "Renderer did not release its context");
        }
        std::cout << "D3D11 BGRA/pitch/alpha, state restoration, help and resize/reinitialization passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
