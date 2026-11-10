#include "PCH.h"
#include "Renderer.h"

#include <d3dcompiler.h>

namespace
{
    using Microsoft::WRL::ComPtr;
    constexpr char shader[] = R"(
        struct Vertex { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
        Vertex vs(uint id : SV_VertexID) {
            Vertex v;
            v.uv = float2((id << 1) & 2, id & 2);
            v.position = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
            return v;
        }
        Texture2D image : register(t0);
        SamplerState filtering : register(s0);
        float4 ps(Vertex v) : SV_TARGET { return float4(image.Sample(filtering, v.uv).rgb, 1); }
    )";

    template <class T> struct ShaderState
    {
        ComPtr<T> shader;
        std::array<ID3D11ClassInstance*, 256> classes{};
        UINT count{ 256 };
        ~ShaderState() { for (UINT i = 0; i < count; ++i) if (classes[i]) classes[i]->Release(); }
    };

    // Restore every state touched by our draw, including dynamic shader linkage.
    // No backbuffer/RTV is retained, so ResizeBuffers is never blocked by MMVP.
    struct SavedState
    {
        ID3D11DeviceContext* context;
        ShaderState<ID3D11VertexShader> vs;
        ShaderState<ID3D11PixelShader> ps;
        ShaderState<ID3D11GeometryShader> gs;
        ShaderState<ID3D11HullShader> hs;
        ShaderState<ID3D11DomainShader> ds;
        ComPtr<ID3D11ShaderResourceView> resource;
        ComPtr<ID3D11SamplerState> sampler;
        ComPtr<ID3D11InputLayout> layout;
        ComPtr<ID3D11RasterizerState> rasterizer;
        ComPtr<ID3D11BlendState> blend;
        ComPtr<ID3D11DepthStencilState> depth;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        std::array<D3D11_VIEWPORT, 16> viewports{};
        UINT viewportCount{ 16 }, sampleMask{}, stencil{};
        FLOAT blendFactor[4]{};

        explicit SavedState(ID3D11DeviceContext* c) : context(c)
        {
            c->VSGetShader(&vs.shader, vs.classes.data(), &vs.count);
            c->PSGetShader(&ps.shader, ps.classes.data(), &ps.count);
            c->GSGetShader(&gs.shader, gs.classes.data(), &gs.count);
            c->HSGetShader(&hs.shader, hs.classes.data(), &hs.count);
            c->DSGetShader(&ds.shader, ds.classes.data(), &ds.count);
            c->PSGetShaderResources(0, 1, &resource);
            c->PSGetSamplers(0, 1, &sampler);
            c->IAGetInputLayout(&layout);
            c->IAGetPrimitiveTopology(&topology);
            c->RSGetState(&rasterizer);
            c->RSGetViewports(&viewportCount, viewports.data());
            c->OMGetBlendState(&blend, blendFactor, &sampleMask);
            c->OMGetDepthStencilState(&depth, &stencil);
        }
        ~SavedState()
        {
            context->VSSetShader(vs.shader.Get(), vs.classes.data(), vs.count);
            context->PSSetShader(ps.shader.Get(), ps.classes.data(), ps.count);
            context->GSSetShader(gs.shader.Get(), gs.classes.data(), gs.count);
            context->HSSetShader(hs.shader.Get(), hs.classes.data(), hs.count);
            context->DSSetShader(ds.shader.Get(), ds.classes.data(), ds.count);
            context->PSSetShaderResources(0, 1, resource.GetAddressOf());
            context->PSSetSamplers(0, 1, sampler.GetAddressOf());
            context->IASetInputLayout(layout.Get());
            context->IASetPrimitiveTopology(topology);
            context->RSSetState(rasterizer.Get());
            context->RSSetViewports(viewportCount, viewports.data());
            context->OMSetBlendState(blend.Get(), blendFactor, sampleMask);
            context->OMSetDepthStencilState(depth.Get(), stencil);
        }
    };
}

bool Skyrim::Renderer::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!device || !context) return false;
    if (device_.Get() == device && context_.Get() == context && pixelShader_) return true;
    Clear();
    device_ = device;
    context_ = context;
    ComPtr<ID3DBlob> vs, ps, error;
    HRESULT hr = D3DCompile(shader, sizeof(shader) - 1, "MMVP", nullptr, nullptr,
                            "vs", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &error);
    if (SUCCEEDED(hr)) hr = D3DCompile(shader, sizeof(shader) - 1, "MMVP", nullptr, nullptr,
                            "ps", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, error.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertexShader_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixelShader_);
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sampler, &sampler_);
    D3D11_RASTERIZER_DESC rasterizer{};
    rasterizer.FillMode = D3D11_FILL_SOLID;
    rasterizer.CullMode = D3D11_CULL_NONE;
    rasterizer.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rasterizer, &rasterizer_);
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&blend, &blend_);
    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&depth, &depth_);
    if (FAILED(hr)) {
        spdlog::error("D3D11 presentation initialization failed: {:08X}", unsigned(hr));
        if (error) spdlog::error("{}", static_cast<const char*>(error->GetBufferPointer()));
        Clear();
        return false;
    }
    spdlog::info("Initialized Skyrim D3D11 video presentation");
    return true;
}

bool Skyrim::Renderer::TargetSize(std::uint32_t& width, std::uint32_t& height) const
{
    if (!context_) return false;
    ComPtr<ID3D11RenderTargetView> target;
    context_->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return false;
    ComPtr<ID3D11Resource> resource;
    target->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return false;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    width = desc.Width;
    height = desc.Height;
    return width && height;
}

bool Skyrim::Renderer::Upload(const VideoFrame& frame)
{
    if (!frame.width || !frame.height || frame.width > 16384 || frame.height > 16384 ||
        frame.rowPitch < std::uint64_t(frame.width) * 4 ||
        frame.pixels.size() < std::uint64_t(frame.rowPitch) * frame.height) return false;
    if (!video_ || width_ != frame.width || height_ != frame.height) {
        videoView_.Reset();
        video_.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = frame.width;
        desc.Height = frame.height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &video_)) ||
            FAILED(device_->CreateShaderResourceView(video_.Get(), nullptr, &videoView_))) return false;
        width_ = frame.width;
        height_ = frame.height;
        serial_ = 0;
    }
    if (serial_ == frame.serial) return true;
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context_->Map(video_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return false;
    if (map.RowPitch < frame.width * 4) {
        context_->Unmap(video_.Get(), 0);
        return false;
    }
    for (std::uint32_t row = 0; row < frame.height; ++row)
        std::memcpy(static_cast<std::uint8_t*>(map.pData) + std::size_t(row) * map.RowPitch,
                    frame.pixels.data() + std::size_t(row) * frame.rowPitch, std::size_t(frame.width) * 4);
    context_->Unmap(video_.Get(), 0);
    serial_ = frame.serial;
    return true;
}

bool Skyrim::Renderer::MakeHelp(const std::wstring& text, std::uint32_t screenWidth)
{
    const auto width = std::min<std::uint32_t>(960, screenWidth > 32 ? screenWidth - 32 : screenWidth);
    if (text == helpText_ && width == helpWidth_ && helpView_) return true;
    if (!width) return false;
    constexpr std::uint32_t height = 116;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits{};
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return false;
    }
    auto previousBitmap = SelectObject(dc, bitmap);
    HFONT font = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    auto previousFont = font ? SelectObject(dc, font) : nullptr;
    auto* pixels = static_cast<std::uint32_t*>(bits);
    std::fill_n(pixels, std::size_t(width) * height, 0xFF181818U);
    SetTextColor(dc, RGB(245, 245, 245));
    SetBkMode(dc, TRANSPARENT);
    RECT rect{ 10, 8, static_cast<LONG>(width) - 10, static_cast<LONG>(height) - 8 };
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    GdiFlush();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{ bits, width * 4, 0 };
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    HRESULT hr = device_->CreateTexture2D(&desc, &data, &texture);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(texture.Get(), nullptr, &view);
    if (font) { SelectObject(dc, previousFont); DeleteObject(font); }
    SelectObject(dc, previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    if (FAILED(hr)) return false;
    helpView_ = view;
    helpText_ = text;
    helpWidth_ = width;
    helpHeight_ = height;
    return true;
}

bool Skyrim::Renderer::Draw(const std::shared_ptr<const VideoFrame>& frame,
    const std::wstring& help, std::uint32_t width, std::uint32_t height)
{
    if (!context_ || !pixelShader_) return false;
    if (frame && !Upload(*frame)) return false;
    if (!frame && help.empty()) return true;
    SavedState state(context_.Get());
    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->PSSetShader(pixelShader_.Get(), nullptr, 0);
    context_->GSSetShader(nullptr, nullptr, 0);
    context_->HSSetShader(nullptr, nullptr, 0);
    context_->DSSetShader(nullptr, nullptr, 0);
    context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    context_->RSSetState(rasterizer_.Get());
    context_->OMSetBlendState(blend_.Get(), nullptr, 0xFFFFFFFF);
    context_->OMSetDepthStencilState(depth_.Get(), 0);
    D3D11_VIEWPORT viewport{ 0, 0, float(width), float(height), 0, 1 };
    if (frame) {
        context_->RSSetViewports(1, &viewport);
        context_->PSSetShaderResources(0, 1, videoView_.GetAddressOf());
        context_->Draw(3, 0);
    }
    if (!help.empty() && MakeHelp(help, width)) {
        viewport = { 16, 16, float(helpWidth_), float(helpHeight_), 0, 1 };
        context_->RSSetViewports(1, &viewport);
        context_->PSSetShaderResources(0, 1, helpView_.GetAddressOf());
        context_->Draw(3, 0);
    }
    return true;
}

bool Skyrim::Renderer::DrawTo(ID3D11RenderTargetView* target,
    const std::shared_ptr<const VideoFrame>& frame, const std::wstring& help,
    std::uint32_t width, std::uint32_t height)
{
    if (!context_ || !target) return false;
    ComPtr<ID3D11RenderTargetView> previous;
    ComPtr<ID3D11DepthStencilView> previousDepth;
    context_->OMGetRenderTargets(1, &previous, &previousDepth);
    context_->OMSetRenderTargets(1, &target, nullptr);
    const bool drawn = Draw(frame, help, width, height);
    context_->OMSetRenderTargets(1, previous.GetAddressOf(), previousDepth.Get());
    return drawn;
}

void Skyrim::Renderer::Clear()
{
    videoView_.Reset(); video_.Reset(); helpView_.Reset();
    vertexShader_.Reset(); pixelShader_.Reset(); sampler_.Reset();
    rasterizer_.Reset(); blend_.Reset(); depth_.Reset();
    context_.Reset(); device_.Reset();
    width_ = height_ = helpWidth_ = helpHeight_ = 0;
    serial_ = 0;
    helpText_.clear();
}
