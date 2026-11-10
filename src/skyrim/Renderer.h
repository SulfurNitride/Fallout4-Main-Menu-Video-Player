#pragma once

#include "VideoFrame.h"
#include <d3d11.h>
#include <wrl/client.h>

namespace Skyrim
{
    class Renderer
    {
      public:
        bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context);
        bool TargetSize(std::uint32_t& width, std::uint32_t& height) const;
        bool Draw(const std::shared_ptr<const VideoFrame>& frame,
                  const std::wstring& help, std::uint32_t width, std::uint32_t height);
        // Draw into an explicit target (e.g. a swap-chain back buffer) and restore the
        // previously bound render targets.
        bool DrawTo(ID3D11RenderTargetView* target, const std::shared_ptr<const VideoFrame>& frame,
                    const std::wstring& help, std::uint32_t width, std::uint32_t height);
        void Clear();

      private:
        bool Upload(const VideoFrame& frame);
        bool MakeHelp(const std::wstring& text, std::uint32_t width);
        template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11DeviceContext> context_;
        ComPtr<ID3D11VertexShader> vertexShader_;
        ComPtr<ID3D11PixelShader> pixelShader_;
        ComPtr<ID3D11SamplerState> sampler_;
        ComPtr<ID3D11RasterizerState> rasterizer_;
        ComPtr<ID3D11BlendState> blend_;
        ComPtr<ID3D11DepthStencilState> depth_;
        ComPtr<ID3D11Texture2D> video_;
        ComPtr<ID3D11ShaderResourceView> videoView_;
        ComPtr<ID3D11ShaderResourceView> helpView_;
        std::uint32_t width_{}, height_{}, helpWidth_{}, helpHeight_{};
        std::uint64_t serial_{};
        std::wstring helpText_;
    };
}
