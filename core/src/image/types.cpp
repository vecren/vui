module vui;
import :image.types;
import :image.memory;
import licolor;
using namespace rstd::prelude;
using rstd::bytes::Bytes;
using rstd::bytes::BytesMut;

namespace vui {
auto ImageData::make(Index width, Index height, Scalar density, ImageTextureOptions options, Levels levels, Serial bytes,
                     ImageFormat format) -> Result<ImageData, ImageError> {
    auto data = rstd::sync::Arc<Data>::try_make_in(image_allocator(ImageMemoryKind::Control),
                                                   width,
                                                   height,
                                                   density,
                                                   options,
                                                   rstd::move(levels),
                                                   bytes,
                                                   format);
    if (!data)
        return Err(ImageError::Limit);
    return Ok(ImageData(rstd::move(data).unwrap()));
}

auto ImageData::rgba8_srgb_owned(Index width, Index height, Bytes pixels, Scalar density)
    -> Result<ImageData, ImageError> {
    auto valid = validate_dimensions(width, height, density);
    if (!valid)
        return Err(valid.unwrap_err());
    const auto bytes = pixels.len().to_primitive();
    if (bytes != Serial(width) * height * 4)
        return Err(ImageError::InvalidValue);
    auto owned = Levels::try_with_capacity_in(usize(1), image_allocator(ImageMemoryKind::Control));
    if (!owned)
        return Err(ImageError::Limit);
    owned->push(rstd::move(pixels));
    return make(width, height, density, {}, rstd::move(owned).unwrap(), bytes);
}

auto ImageData::rgba8_srgb_mipmaps(slice<ImageMipLevel> levels, ImageTextureOptions options, Scalar density)
    -> Result<ImageData, ImageError> {
    if (levels.is_empty() || !options.valid())
        return Err(ImageError::InvalidValue);
    const auto width = levels[usize()].width, height = levels[usize()].height;
    auto valid = validate_dimensions(width, height, density);
    if (!valid)
        return Err(valid.unwrap_err());
    auto w = width, h = height;
    Serial bytes {};
    for (usize i {}; i < levels.len(); ++i) {
        const auto &level = levels[i];
        if (level.width != w || level.height != h || level.pixels.len().to_primitive() != Serial(w) * h * 4)
            return Err(ImageError::InvalidValue);
        if (level.pixels.len().to_primitive() > ~Serial {} - bytes)
            return Err(ImageError::Limit);
        bytes += level.pixels.len().to_primitive();
        if (w == 1 && h == 1 && i + usize(1) < levels.len())
            return Err(ImageError::InvalidValue);
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    auto owned = Levels::try_with_capacity_in(levels.len(), image_allocator(ImageMemoryKind::Control));
    if (!owned)
        return Err(ImageError::Limit);
    for (const auto &level : levels) {
        auto raster = BytesMut::try_with_capacity_in(level.pixels.len(), image_allocator(ImageMemoryKind::Pixels));
        if (!raster)
            return Err(ImageError::Limit);
        raster->put_slice(slice<u8>::from_raw_parts(reinterpret_cast<const rstd::byte *>(level.pixels.as_raw_ptr()), level.pixels.len()));
        owned->push(raster->freeze());
    }
    return make(width, height, density, options, rstd::move(owned).unwrap(), bytes);
}

auto ImageData::compressed() const -> Result<ImageData, ImageError> {
    if (!valid() || mip_count() != 1)
        return Err(ImageError::InvalidValue);
    if (format() != ImageFormat::Rgba8Srgb)
        return Ok(ImageData(*this));
    const licolor::PixelView view { u32(width()), u32(height()), licolor::PixelFormat::Rgba8,
                                    usize(width()) * usize(4), data_->levels[usize()].as_slice() };
    auto result = licolor::encode_bc_srgb(view, view.bytes.len(), image_allocator(ImageMemoryKind::Pixels));
    if (!result)
        return Err(ImageError::Limit);
    auto compressed = rstd::move(result).unwrap();
    const auto encoding = compressed.format == licolor::BcFormat::Bc1 ? ImageFormat::Bc1Srgb : ImageFormat::Bc3Srgb;
    const auto bytes = compressed.bytes.len().to_primitive();
    auto levels = Levels::try_with_capacity_in(usize(1), image_allocator(ImageMemoryKind::Control));
    if (!levels)
        return Err(ImageError::Limit);
    levels->push(Bytes::from_vec(rstd::move(compressed.bytes)));
    auto encoded = make(width(), height(), density(), texture_options(), rstd::move(levels).unwrap(), bytes, encoding);
    if (encoded) {
        encoded->retain_on_gpu_ = retain_on_gpu_;
        if (metadata_)
            encoded->metadata_ = Some(metadata_->clone());
    }
    return encoded;
}

auto ImageData::operator==(const ImageData &other) const -> bool {
    return id() == other.id() && retain_on_gpu_ == other.retain_on_gpu_ && metadata_.is_some() == other.metadata_.is_some() &&
           (!metadata_ || *metadata_ == *other.metadata_);
}
auto ImageData::concurrent_read() const -> bool { return !metadata_ || metadata_->concurrent_read(); }
auto ImageData::without_metadata() const -> ImageData {
    auto result = ImageData(*this);
    result.metadata_ = None();
    return result;
}
auto ImagePlacement::content_position(Point local, ContentBounds bounds) const -> Option<Point> {
    auto inverse = local_to_node.inverse();
    if (inverse.is_none())
        return None();
    local = inverse->map(local);
    const auto &d = destination;
    const auto &s = source;
    if (!finite(local.x) || !finite(local.y) || !d.valid() || d.width <= 0 || d.height <= 0 || !s.valid() ||
        s.width <= 0 || s.height <= 0 ||
        (bounds != ContentBounds::RequireInside && bounds != ContentBounds::AllowOutside) ||
        (bounds == ContentBounds::RequireInside &&
         (local.x < d.x || local.y < d.y || local.x >= d.x + d.width || local.y >= d.y + d.height)))
        return None();
    auto result = Point { s.x + (local.x - d.x) * s.width / d.width, s.y + (local.y - d.y) * s.height / d.height };
    return finite(result.x) && finite(result.y) ? Some(result) : None<Point>();
}
}
