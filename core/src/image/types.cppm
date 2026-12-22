export module vui:image.types;
import :types;
import :metadata;
import :image.memory;
import rstd;
using namespace rstd::prelude;

export namespace vui {
inline constexpr Index image_max_extent = 16384;
inline constexpr Serial image_max_pixels = 16 * 1024 * 1024;
enum class ImageError { InvalidValue,
                        Limit };
enum class ImageFormat { Rgba8Srgb,
                         Bc1Srgb,
                         Bc3Srgb };
enum class ImageFit { Fill,
                      Contain,
                      Cover };
enum class ImageSampling { Nearest,
                           Linear };
enum class ContentBounds { RequireInside,
                           AllowOutside };
// Additive matches straight-alpha SrcAlpha/One for both color and alpha.
enum class ImageBlend { SourceOver,
                        Additive,
                        AdditiveRgb,
                        Plus };
constexpr auto valid(ImageBlend value) -> bool {
    return value == ImageBlend::SourceOver || value == ImageBlend::Additive || value == ImageBlend::AdditiveRgb ||
           value == ImageBlend::Plus;
}
struct ImageRadialFill {
    Scalar amount { 1 };
    // Radians in the normalized destination rectangle, positive clockwise from the right.
    Scalar start_angle { -1.5707963267948966 };
    bool clockwise { true };
    auto valid() const -> bool { return finite(amount) && amount >= 0 && amount <= 1 && finite(start_angle); }
    auto operator==(const ImageRadialFill &) const -> bool = default;
};
enum class ImageWrap { Clamp,
                       Repeat,
                       Mirror };
enum class ImageMipmapSampling { None,
                                 Nearest,
                                 Linear };
struct ImageTextureOptions {
    ImageWrap wrap_u { ImageWrap::Clamp }, wrap_v { ImageWrap::Clamp };
    ImageMipmapSampling mipmaps { ImageMipmapSampling::None };
    Scalar mip_bias {};
    Scalar max_anisotropy { 1 };
    auto valid() const -> bool {
        return unsigned(wrap_u) <= unsigned(ImageWrap::Mirror) && unsigned(wrap_v) <= unsigned(ImageWrap::Mirror) &&
               unsigned(mipmaps) <= unsigned(ImageMipmapSampling::Linear) && finite(mip_bias) && mip_bias >= -16 &&
               mip_bias <= 16 && finite(max_anisotropy) && max_anisotropy >= 1 && max_anisotropy <= 16;
    }
    auto operator==(const ImageTextureOptions &) const -> bool = default;
};
struct ImageMipLevel {
    Index width, height;
    slice<unsigned char> pixels;
};
class ImageResidentRef {
    friend class ImageData;
    Serial id_ {}, bytes_ {};
    Index width_ {}, height_ {};
    Scalar density_ { 1 };
    ImageTextureOptions options_;
    ImageResidentRef(Serial id, Serial bytes, Index width, Index height, Scalar density, ImageTextureOptions options)
        : id_(id), bytes_(bytes), width_(width), height_(height), density_(density), options_(options) {}

  public:
    ImageResidentRef() = default;
    auto valid() const -> bool { return id_ != 0; }
    auto id() const -> Serial { return id_; }
    auto width() const -> Index { return width_; }
    auto height() const -> Index { return height_; }
    auto density() const -> Scalar { return density_; }
    auto natural_size() const -> Size { return { width_ / density_, height_ / density_ }; }
    auto byte_size() const -> Serial { return bytes_; }
    auto texture_options() const -> ImageTextureOptions { return options_; }
    auto valid_source(Rect source) const -> bool {
        return valid() && source.valid() &&
               (options_.wrap_u != ImageWrap::Clamp || (source.x >= 0 && source.x + source.width <= width_)) &&
               (options_.wrap_v != ImageWrap::Clamp || (source.y >= 0 && source.y + source.height <= height_));
    }
    auto operator==(const ImageResidentRef &) const -> bool = default;
};
struct ImageResidentRequest {
    ImageResidentRef image;
    Serial ticket {};
    auto valid() const -> bool { return ticket != 0 && image.valid(); }
    auto operator==(const ImageResidentRequest &) const -> bool = default;
};
struct ImageResidentResult {
    Serial ticket {}, image_id {};
    bool bound {};
    auto operator==(const ImageResidentResult &) const -> bool = default;
};
struct ImageRegionUpdate {
    Serial previous {};
    Index x {}, y {}, width {}, height {};
    bool preview {};
};
class ImageData {
    friend struct ImageStreamPublisher;
    using Levels = ::alloc::vec::Vec<rstd::bytes::Bytes, rstd::alloc::SharedAllocator>;
    struct Data {
        Serial id { new_session() };
        Index width, height;
        Scalar density;
        ImageTextureOptions options;
        Levels levels;
        Serial bytes;
        ImageFormat format;
        ImageRegionUpdate update;
        Data(Index w, Index h, Scalar d, ImageTextureOptions o, Levels p, Serial b, ImageFormat f)
            : width(w), height(h), density(d), options(o), levels(rstd::move(p)), bytes(b), format(f) {}
    };
    rstd::sync::Arc<Data> data_;
    Option<detail::FrameMetadata> metadata_;
    bool retain_on_gpu_ {};
    explicit ImageData(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}
    void set_update(const ImageData *previous, Index x, Index y, Index w, Index h, bool preview) {
        if (format() != ImageFormat::Rgba8Srgb || mip_count() != 1 || texture_options() != ImageTextureOptions {})
            return;
        auto data = data_.get_mut();
        if (!data)
            return;
        auto &next = **data;
        next.update.preview = preview;
        if (previous && previous->data_->update.preview && previous->width() == next.width && previous->height() == next.height &&
            w && h && x < next.width && y < next.height && w <= next.width - x && h <= next.height - y &&
            (w != next.width || h != next.height))
            next.update = { previous->id(), x, y, w, h, preview };
    }
    static auto make(Index width, Index height, Scalar density, ImageTextureOptions options, Levels levels, Serial bytes,
                     ImageFormat format = ImageFormat::Rgba8Srgb) -> Result<ImageData, ImageError>;

  public:
    ImageData(const ImageData &other) : data_(other.data_.clone()), retain_on_gpu_(other.retain_on_gpu_) {
        if (other.metadata_)
            metadata_ = Some(other.metadata_->clone());
    }
    auto operator=(const ImageData &other) -> ImageData & {
        if (this != &other) {
            data_ = other.data_.clone();
            metadata_ = other.metadata_ ? Some(other.metadata_->clone()) : None<detail::FrameMetadata>();
            retain_on_gpu_ = other.retain_on_gpu_;
        }
        return *this;
    }
    ImageData(ImageData &&) = default;
    auto operator=(ImageData &&) -> ImageData & = default;
    static auto validate_dimensions(Index width, Index height, Scalar density = 1) -> Result<empty, ImageError> {
        if (!width || !height || !finite(density) || density <= 0 || !finite(width / density) ||
            !finite(height / density))
            return Err(ImageError::InvalidValue);
        if (Serial(width) * height > usize::MAX.to_primitive() / 4)
            return Err(ImageError::Limit);
        return Ok(empty {});
    }
    static auto rgba8_srgb_mipmaps(slice<ImageMipLevel> levels, ImageTextureOptions options = {}, Scalar density = 1)
        -> Result<ImageData, ImageError>;
    static auto rgba8_srgb_owned(Index width, Index height, rstd::bytes::Bytes pixels, Scalar density = 1)
        -> Result<ImageData, ImageError>;
    static auto rgba8_srgb(Index width, Index height, slice<unsigned char> pixels, Scalar density = 1)
        -> Result<ImageData, ImageError> {
        const ImageMipLevel level { width, height, pixels };
        return rgba8_srgb_mipmaps(slice<ImageMipLevel>::from_raw_parts(&level, usize(1)), {}, density);
    }
    auto valid() const -> bool { return bool(data_); }
    auto id() const -> Serial { return data_->id; }
    auto region_update() const -> ImageRegionUpdate { return data_->update; }
    auto operator==(const ImageData &other) const -> bool;
    // Opts a sampled use into retaining the uploaded pixels without changing their identity.
    auto with_gpu_retention(bool keep = true) const -> ImageData {
        auto result = ImageData(*this);
        result.retain_on_gpu_ = keep;
        return result;
    }
    auto retain_on_gpu() const -> bool { return retain_on_gpu_; }
    template <class T>
    auto with_metadata(T value, bool concurrent_read = false) const -> ImageData {
        auto result = ImageData(*this);
        result.metadata_ = Some(detail::FrameMetadata::make_in(image_allocator(ImageMemoryKind::Control),
                                                               rstd::move(value),
                                                               concurrent_read));
        return result;
    }
    template <class T>
    auto metadata() const -> const T * { return metadata_ ? metadata_->get<T>() : nullptr; }
    auto concurrent_read() const -> bool;
    auto without_metadata() const -> ImageData;
    auto width() const -> Index { return data_->width; }
    auto height() const -> Index { return data_->height; }
    auto density() const -> Scalar { return data_->density; }
    auto natural_size() const -> Size { return { width() / density(), height() / density() }; }
    // Single-level sRGB images are encoded as opaque BC1 or premultiplied BC3.
    auto compressed() const -> Result<ImageData, ImageError>;
    auto format() const -> ImageFormat { return data_->format; }
    auto block_data() const -> Option<rstd::bytes::Bytes> {
        if (format() == ImageFormat::Rgba8Srgb)
            return None();
        return Some(data_->levels[usize()].clone());
    }
    // Only straight RGBA8 images expose a raster.
    auto rgba8_bytes() const -> Option<rstd::bytes::Bytes> {
        if (format() != ImageFormat::Rgba8Srgb)
            return None();
        return Some(data_->levels[usize()].clone());
    }
    auto pixels() const -> slice<unsigned char> {
        if (format() != ImageFormat::Rgba8Srgb)
            return {};
        return mip_level(0).unwrap().pixels;
    }
    auto byte_size() const -> Serial { return data_->bytes; }
    auto mip_count() const -> Index { return Index(data_->levels.len().to_primitive()); }
    auto texture_options() const -> ImageTextureOptions { return data_->options; }
    // Describes a texture already uploaded from this image, without owning decoded pixels.
    auto resident_ref() const -> ImageResidentRef {
        if (!valid())
            return {};
        return { id(), byte_size(), width(), height(), density(), texture_options() };
    }
    auto valid_source(Rect source) const -> bool {
        if (!source.valid())
            return false;
        return (data_->options.wrap_u != ImageWrap::Clamp || (source.x >= 0 && source.x + source.width <= width())) &&
               (data_->options.wrap_v != ImageWrap::Clamp || (source.y >= 0 && source.y + source.height <= height()));
    }
    auto mip_level(Index index) const -> Result<ImageMipLevel, ImageError> {
        if (index >= mip_count() || format() != ImageFormat::Rgba8Srgb)
            return Err(ImageError::InvalidValue);
        Index w = width() >> index, h = height() >> index;
        const auto bytes = data_->levels[usize(index)].as_slice();
        return Ok(ImageMipLevel { w ? w : 1, h ? h : 1, slice<unsigned char>::from_raw_parts(reinterpret_cast<const unsigned char *>(bytes.as_raw_ptr()), bytes.len()) });
    }
};
enum class ImageEdges : unsigned { None = 0,
                                   Left = 1,
                                   Top = 2,
                                   Right = 4,
                                   Bottom = 8,
                                   All = 15 };
inline constexpr auto operator|(ImageEdges left, ImageEdges right) -> ImageEdges {
    return static_cast<ImageEdges>(static_cast<unsigned>(left) | static_cast<unsigned>(right));
}
struct ImagePlacement {
    Rect destination, source;
    ImageEdges edges { ImageEdges::All };
    Transform local_to_node;
    auto content_position(Point local, ContentBounds bounds = ContentBounds::RequireInside) const -> Option<Point>;
};
inline auto place_image(Size image, Rect box, ImageFit fit) -> Result<ImagePlacement, ImageError> {
    if (!image.valid() || !image.width || !image.height || !box.valid() ||
        (fit != ImageFit::Fill && fit != ImageFit::Contain && fit != ImageFit::Cover))
        return Err(ImageError::InvalidValue);
    ImagePlacement result { box, { 0, 0, Scalar(image.width), Scalar(image.height) } };
    if (!box.width || !box.height || fit == ImageFit::Fill)
        return Ok(result);
    auto sx = box.width / image.width, sy = box.height / image.height;
    if (fit == ImageFit::Contain) {
        auto scale = sx < sy ? sx : sy;
        result.destination.width = image.width * scale;
        result.destination.height = image.height * scale;
        if (result.destination.width > box.width)
            result.destination.width = box.width;
        if (result.destination.height > box.height)
            result.destination.height = box.height;
        result.destination.x += (box.width - result.destination.width) / 2;
        result.destination.y += (box.height - result.destination.height) / 2;
    } else {
        auto scale = sx > sy ? sx : sy;
        result.source.width = sx >= sy ? image.width : box.width / scale;
        result.source.height = sy >= sx ? image.height : box.height / scale;
        if (result.source.width > image.width)
            result.source.width = image.width;
        if (result.source.height > image.height)
            result.source.height = image.height;
        result.source.x = (image.width - result.source.width) / 2;
        result.source.y = (image.height - result.source.height) / 2;
    }
    if (!result.destination.valid() || !result.source.valid())
        return Err(ImageError::InvalidValue);
    return Ok(result);
}
inline auto place_image(const ImageData &image, Rect box, ImageFit fit) -> Result<ImagePlacement, ImageError> {
    return place_image(Size { Scalar(image.width()), Scalar(image.height()) }, box, fit);
}
} // namespace vui
