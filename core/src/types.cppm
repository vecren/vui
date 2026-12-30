export module vui:types;
export import vecdraw;
import rstd;

export namespace vui {
using vecdraw::BackdropBlurOptions;
using vecdraw::BackdropCapture;
using vecdraw::BackdropEffect;
using vecdraw::BackdropPass;
using vecdraw::BackdropSampling;
using vecdraw::Clip;
using vecdraw::ClipSlot;
using vecdraw::Color;
using vecdraw::ContentAlpha;
using vecdraw::ContentBounds;
using vecdraw::ContentColorSpace;
using vecdraw::ContentError;
using vecdraw::ContentFormat;
using vecdraw::ContentOrigin;
using vecdraw::CornerRadii;
using vecdraw::CornerRounding;
using vecdraw::DrawColorSource;
using vecdraw::DrawError;
using vecdraw::DrawOp;
using vecdraw::EffectError;
using vecdraw::EffectInputs;
using vecdraw::EffectLayout;
using vecdraw::EffectParams;
using vecdraw::EffectProgram;
using vecdraw::EffectScale;
using vecdraw::FilterComposite;
using vecdraw::FilterKind;
using vecdraw::FilterPrecision;
using vecdraw::FilterShader;
using vecdraw::FilterShaderBinding;
using vecdraw::FilterStep;
using vecdraw::FontFace;
using vecdraw::FontInstance;
using vecdraw::FontMetrics;
using vecdraw::FontRasterizer;
using vecdraw::FontSource;
using vecdraw::FrameClipBounds;
using vecdraw::GlyphBitmap;
using vecdraw::GlyphHinting;
using vecdraw::Gradient;
using vecdraw::GradientChannels;
using vecdraw::GradientInterpolation;
using vecdraw::GradientKind;
using vecdraw::GradientMapping;
using vecdraw::GradientPaint;
using vecdraw::GradientSpread;
using vecdraw::GradientStop;
using vecdraw::GraphicsLayerProperties;
using vecdraw::Identity;
using vecdraw::ImageBlend;
using vecdraw::ImageData;
using vecdraw::ImageEdges;
using vecdraw::ImageError;
using vecdraw::ImageFit;
using vecdraw::ImageFormat;
using vecdraw::ImageMemoryKind;
using vecdraw::ImageMipLevel;
using vecdraw::ImageMipmapSampling;
using vecdraw::ImagePlacement;
using vecdraw::ImageRadialFill;
using vecdraw::ImageRasterSpec;
using vecdraw::ImageRasterTarget;
using vecdraw::ImageRegion;
using vecdraw::ImageRegionUpdate;
using vecdraw::ImageResidentRef;
using vecdraw::ImageResidentRequest;
using vecdraw::ImageResidentResult;
using vecdraw::ImageSampling;
using vecdraw::ImageTextureOptions;
using vecdraw::ImageWrap;
using vecdraw::Index;
using vecdraw::InlineSlot;
using vecdraw::Insertion;
using vecdraw::Insets;
using vecdraw::LayerBlend;
using vecdraw::LayerColorSpace;
using vecdraw::LayerFilter;
using vecdraw::LayerPaint;
using vecdraw::LinearWaveStroke;
using vecdraw::MaskMode;
using vecdraw::Morph;
using vecdraw::NinePatchRegion;
using vecdraw::NinePatchSpec;
using vecdraw::Path;
using vecdraw::PathClip;
using vecdraw::PathClipKind;
using vecdraw::PathCommand;
using vecdraw::PathError;
using vecdraw::PathFillRule;
using vecdraw::PathStroke;
using vecdraw::PathVerb;
using vecdraw::PixelSize;
using vecdraw::Point;
using vecdraw::PolygonError;
using vecdraw::RecordingError;
using vecdraw::RecordingSummary;
using vecdraw::Rect;
using vecdraw::RoundedPolygon;
using vecdraw::Scalar;
using vecdraw::ScenePlacement;
using vecdraw::ScopeSlot;
using vecdraw::Serial;
using vecdraw::Shape;
using vecdraw::ShapeKind;
using vecdraw::ShapeShadow;
using vecdraw::Size;
using vecdraw::StrokeCap;
using vecdraw::StrokeDash;
using vecdraw::StrokeDashValue;
using vecdraw::StrokeJoin;
using vecdraw::TextAffinity;
using vecdraw::TextAlignment;
using vecdraw::TextAutoSize;
using vecdraw::TextBoundaries;
using vecdraw::TextBoundaryBias;
using vecdraw::TextCaret;
using vecdraw::TextColorSpan;
using vecdraw::TextColors;
using vecdraw::TextDecorationRect;
using vecdraw::TextDecorationSpan;
using vecdraw::TextDecorations;
using vecdraw::TextDirection;
using vecdraw::TextEffects;
using vecdraw::TextError;
using vecdraw::TextFontSpan;
using vecdraw::TextFontSpans;
using vecdraw::TextFontStyle;
using vecdraw::TextFormat;
using vecdraw::TextFormatBuilder;
using vecdraw::TextFormatValue;
using vecdraw::TextGlyph;
using vecdraw::TextHit;
using vecdraw::TextInlineBox;
using vecdraw::TextInlineImage;
using vecdraw::TextInlineImagePlacement;
using vecdraw::TextInlineImages;
using vecdraw::TextInlineObject;
using vecdraw::TextInlineObjects;
using vecdraw::TextInlineUnit;
using vecdraw::TextLayout;
using vecdraw::TextLayoutData;
using vecdraw::TextLine;
using vecdraw::TextLineAdvance;
using vecdraw::TextLineBreaks;
using vecdraw::TextLineHeightAlignment;
using vecdraw::TextOverflow;
using vecdraw::TextPlacement;
using vecdraw::TextQueries;
using vecdraw::TextRange;
using vecdraw::TextRangeBox;
using vecdraw::TextRequest;
using vecdraw::TextRun;
using vecdraw::TextService;
using vecdraw::TextSpacing;
using vecdraw::TextSpacingArithmetic;
using vecdraw::TextSpacingUnit;
using vecdraw::TextWhitespace;
using vecdraw::TextWord;
using vecdraw::TextWrap;
using vecdraw::TextureFrame;
using vecdraw::TextureFrameInfo;
using vecdraw::TextureResource;
using vecdraw::Transform;
using vecdraw::compute_nine_patch;
using vecdraw::effect_params;
using vecdraw::finite;
using vecdraw::image_allocator;
using vecdraw::image_max_extent;
using vecdraw::image_max_pixels;
using vecdraw::max_backdrop_passes;
using vecdraw::max_effect_inputs;
using vecdraw::new_session;
using vecdraw::place_image;
using vecdraw::valid;

namespace gpu {
using vecdraw::gpu::GradientWord;
using vecdraw::gpu::GradientLimit;
using vecdraw::gpu::encode_gradient;
}
namespace detail {
using vecdraw::detail::EffectProgramAccess;
using vecdraw::detail::FrameMetadata;
}
namespace cpu = vecdraw::cpu;

struct FrameTiming {
    Serial now_ns {};
    rstd::Option<Serial> expected_present_ns;
    rstd::Option<Serial> sample_ns;
    rstd::Option<Serial> deadline_ns;
    rstd::Option<Serial> platform_frame_id;

    auto sample_time_ns() const -> Serial { return sample_ns.is_some() ? *sample_ns : now_ns; }
};

enum class [[pmacro::derive("rstd::Debug", "rstd::Display", "rstd::TryFrom")]] UiError {
    InvalidId,
    InvalidValue,
    Cycle,
    Root,
    MissingChild,
    Limit,
    Routing,
    Cancelled,
    LayoutPending,
    TextServiceMissing,
    TextLayoutFailed,
    LayoutFailed,
    PaintFailed,
    PropertyOwned,
    StaleBase,
    UnsupportedIntrinsic
};

struct UiTag;
using RenderTag = vecdraw::DrawTag;
using UiId = Identity<UiTag>;
using RenderId = Identity<RenderTag>;
struct [[pmacro::derive("rstd::PartialEq", "rstd::Eq", "rstd::Hash")]] UiRelation {
    UiId parent, child;
    Serial generation {};
};

} // namespace vui

export namespace rstd {
template <>
struct Impl<error::Error, vui::UiError> : ImplBase<vui::UiError> {};

template <>
struct Impl<convert::From<vecdraw::DrawError>, vui::UiError> {
    static constexpr auto from(vecdraw::DrawError error) -> vui::UiError {
        switch (error) {
        case vecdraw::DrawError::Limit:
            return vui::UiError::Limit;
        case vecdraw::DrawError::InvalidId:
            return vui::UiError::InvalidId;
        case vecdraw::DrawError::PaintFailed:
            return vui::UiError::PaintFailed;
        case vecdraw::DrawError::InvalidValue:
            return vui::UiError::InvalidValue;
        }
        return vui::UiError::InvalidValue;
    }
};
}
