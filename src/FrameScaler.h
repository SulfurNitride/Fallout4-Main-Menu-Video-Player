#pragma once

#include "ScalingAlgorithm.h"

#include <initializer_list>
#include <string>

struct AVFilterContext;
struct AVFilterGraph;
struct AVFrame;
struct SwsContext;

namespace VideoScaling
{
    class FrameScaler
    {
      public:
        FrameScaler() = default;
        ~FrameScaler();
        FrameScaler(const FrameScaler&) = delete;
        FrameScaler& operator=(const FrameScaler&) = delete;

        void Reset() noexcept;

        // `toneMapHdr`: convert PQ/HLG sources to SDR. Fallout's menu surface
        // is 8-bit SDR, so untreated HDR video looks dim and washed out.
        [[nodiscard]] bool Scale(AVFrame* source,
                                 AVFrame* destination,
                                 ScalingAlgorithm requested,
                                 bool toneMapHdr = true);
        [[nodiscard]] ScalingAlgorithm ActiveAlgorithm() const noexcept;
        [[nodiscard]] bool UsedDirectCopy() const noexcept;
        [[nodiscard]] bool FellBackToBicubic() const noexcept;
        // The current source is HDR and is being tone mapped to SDR.
        [[nodiscard]] bool ToneMappingHdr() const noexcept;
        // The source is HDR but tone mapping could not be set up, so it is
        // being shown unconverted.
        [[nodiscard]] bool HdrToneMapUnavailable() const noexcept;
        [[nodiscard]] const std::string& LastError() const noexcept;

      private:
        struct Signature
        {
            int inputWidth{ 0 };
            int inputHeight{ 0 };
            int inputFormat{ -1 };
            int inputPrimaries{ 0 };
            int inputTransfer{ 0 };
            int inputColorSpace{ 0 };
            int inputColorRange{ 0 };
            int outputWidth{ 0 };
            int outputHeight{ 0 };
            int outputFormat{ -1 };
            ScalingAlgorithm requested{ ScalingAlgorithm::Bicubic };
            bool toneMapHdr{ true };

            [[nodiscard]] bool operator==(const Signature&) const = default;
        };

        [[nodiscard]] bool Configure(const Signature& signature);
        [[nodiscard]] bool ConfigureSws(const Signature& signature,
                                        ScalingAlgorithm algorithm);
        [[nodiscard]] bool ConfigureSpline36(const Signature& signature);
        [[nodiscard]] bool ConfigureHdr(const Signature& signature);
        // Shared filter-graph construction.
        [[nodiscard]] bool CreateGraphInput(const Signature& signature);
        [[nodiscard]] bool AddFilter(::AVFilterContext*& context,
                                     const char* filterName,
                                     const char* instanceName,
                                     const std::string& options);
        [[nodiscard]] bool FinishGraph(
            std::initializer_list<::AVFilterContext*> chain);
        [[nodiscard]] bool ScaleSws(AVFrame* source, AVFrame* destination);
        [[nodiscard]] bool ScaleGraph(AVFrame* source, AVFrame* destination);
        void ResetBackend() noexcept;
        void SetError(std::string_view operation, int error);

        Signature signature_{};
        bool configured_{ false };
        bool directCopy_{ false };
        bool fellBack_{ false };
        bool hdrToneMapped_{ false };
        bool hdrUnavailable_{ false };
        ScalingAlgorithm active_{ ScalingAlgorithm::Bicubic };
        ::SwsContext* sws_{ nullptr };
        ::AVFilterGraph* graph_{ nullptr };
        ::AVFilterContext* source_{ nullptr };
        ::AVFilterContext* sink_{ nullptr };
        ::AVFrame* filtered_{ nullptr };
        std::string lastError_;
    };
} // namespace VideoScaling
