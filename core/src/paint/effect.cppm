module;
#include <rstd/enum.hpp>
export module vui:paint.effect;
import :content.source;
import :types;

using namespace rstd::prelude;
using rstd::bytes::Bytes;

export namespace vui {
inline constexpr Index max_effect_inputs = 8;
inline constexpr Index max_backdrop_passes = 8;
struct EffectLayout {
    Index abi_version { 1 }, sampler_count { 1 }, params_bytes {};
    auto input_capacity() const -> Index { return abi_version == 1 ? 4 : abi_version == 2 ? max_effect_inputs
                                                                                          : 0; }
    auto valid() const -> bool {
        return sampler_count >= 1 && sampler_count <= input_capacity() && params_bytes <= 1024;
    }
    friend auto operator==(const EffectLayout &, const EffectLayout &) -> bool = default;
};

enum class EffectScale { Full,
                         Half };
struct BackdropSampling {
    Scalar padding_x {}, padding_y {};
    EffectScale scale { EffectScale::Full };
    auto valid() const -> bool {
        return finite(padding_x) && finite(padding_y) && padding_x >= 0 && padding_y >= 0 &&
               (scale == EffectScale::Full || scale == EffectScale::Half);
    }
    friend auto operator==(const BackdropSampling &, const BackdropSampling &) -> bool = default;
};

enum class EffectError { InvalidProgram,
                         InvalidBindings,
                         UnsupportedTarget,
                         Limit };

namespace detail {
struct EffectProgramAccess;
}

class EffectProgram {
    struct Data;
    rstd::sync::Arc<Data> data_;
    explicit EffectProgram(rstd::sync::Arc<Data> data);
    friend struct detail::EffectProgramAccess;

  public:
    EffectProgram(const EffectProgram &);
    auto operator=(const EffectProgram &) -> EffectProgram &;
    EffectProgram(EffectProgram &&) noexcept;
    auto operator=(EffectProgram &&) noexcept -> EffectProgram &;
    ~EffectProgram();

    auto valid() const -> bool;
    auto layout() const -> EffectLayout;
#if LITO_FEAT_WEBGPU
    auto wgsl() const [[clang::lifetimebound]] -> ref<str>;
#else
    auto words() const [[clang::lifetimebound]] -> slice<rstd::uint32_t>;
#endif
    auto entry_point() const [[clang::lifetimebound]] -> ref<str>;
    auto id() const -> Serial;
};

namespace detail {
// The render loader validates the asset before handing it to the frame model.
struct EffectProgramAccess {
#if LITO_FEAT_WEBGPU
    using Source = ref<str>;
#else
    using Words = Vec<rstd::uint32_t, ref<rstd::dyn<rstd::alloc::Allocator>>>;
    using Source = slice<rstd::uint32_t>;
    static auto share_words(const EffectProgram &program) -> rstd::sync::Arc<Words>;
#endif
    static auto from_validated(EffectLayout layout, Source source, ref<str> entry) -> EffectProgram;
};
}

class EffectParams {
    Serial program_id_ {};
    Bytes bytes_;
    EffectParams(Serial program_id, Bytes bytes) : program_id_(program_id), bytes_(rstd::move(bytes)) {}
    friend auto effect_params(const EffectProgram &, Bytes) -> Result<EffectParams, EffectError>;

  public:
    EffectParams(const EffectParams &other) : EffectParams(other.program_id_, other.bytes_.clone()) {}
    auto operator=(const EffectParams &other) -> EffectParams & {
        if (this != &other)
            *this = EffectParams(other);
        return *this;
    }
    EffectParams(EffectParams &&other) noexcept
        : EffectParams(rstd::exchange(other.program_id_, Serial {}), rstd::move(other.bytes_)) {}
    auto operator=(EffectParams &&other) noexcept -> EffectParams & {
        if (this != &other) {
            program_id_ = rstd::exchange(other.program_id_, Serial {});
            bytes_ = rstd::move(other.bytes_);
        }
        return *this;
    }
    auto bytes() const [[clang::lifetimebound]] -> slice<rstd::u8> { return bytes_.as_slice(); }
    auto matches(const EffectProgram &program) const -> bool { return program_id_ && program_id_ == program.id(); }
};

auto effect_params(const EffectProgram &program, Bytes uniforms) -> Result<EffectParams, EffectError>;

struct BackdropCapture {
    Scalar padding_x {}, padding_y {};
    EffectScale scale { EffectScale::Full };
    Index max_extent { 2048 };
    friend auto operator==(const BackdropCapture &, const BackdropCapture &) -> bool = default;
};

class EffectInputs {
    Index count_ {};
    Index slots_[max_effect_inputs] {};

  public:
    constexpr EffectInputs() = default;
    template <class... I>
        requires(sizeof...(I) < max_effect_inputs)
    constexpr EffectInputs(Index first, I... rest) : count_(1 + sizeof...(I)), slots_ { first, Index(rest)... } {}
    constexpr auto count() const -> Index { return count_; }
    constexpr auto operator[](Index i) const -> Index { return slots_[i]; }
};

struct BackdropPass {
    using Inputs = EffectInputs;
    EffectProgram program;
    EffectParams params;
    Size resolution; // Logical texture extent; empty for the final pass.
    Inputs inputs;   // Zero is the capture; n refers to pass n - 1.
};

// Each pass uses the padded capture's normalized coordinates, even when the final output is clipped.
class BackdropEffect {
    struct Data;
    rstd::sync::Arc<Data> data_;
    BackdropEffect(BackdropCapture capture, Vec<BackdropPass> passes);

  public:
    BackdropEffect(const BackdropEffect &);
    auto operator=(const BackdropEffect &) -> BackdropEffect &;
    BackdropEffect(BackdropEffect &&) noexcept;
    auto operator=(BackdropEffect &&) noexcept -> BackdropEffect &;
    ~BackdropEffect();

    static auto make(BackdropCapture capture, slice<BackdropPass> passes) -> Result<BackdropEffect, EffectError>;
    auto valid() const -> bool;
    auto capture() const -> BackdropCapture;
    auto passes() const [[clang::lifetimebound]] -> slice<BackdropPass>;
};

class EffectTextureSource {
    RSTD_ENUM(EffectTextureSource, (Image, (ImageData data;)), (Content, (ContentSource source;)))
};

struct EffectTexture {
    EffectTextureSource source;
    Option<Rect> source_pixels;
    ImageSampling sampling { ImageSampling::Linear };

    static auto image(ImageData data, Option<Rect> source_pixels = None(),
                      ImageSampling sampling = ImageSampling::Linear) -> EffectTexture {
        return { EffectTextureSource::Image(rstd::move(data)), source_pixels, sampling };
    }
    static auto content(ContentSource source, Option<Rect> source_pixels = None(),
                        ImageSampling sampling = ImageSampling::Linear) -> EffectTexture {
        return { EffectTextureSource::Content(rstd::move(source)), source_pixels, sampling };
    }
    auto pixels_in(Size extent) const -> Option<Rect>;
};
} // namespace vui
