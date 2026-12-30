module;
#include <rstd/macro.hpp>

module vui;
#if !(defined(__wasm32__) && __is_target_os(unknown))
import :image.animation;
import :image.reader;
import liimage;

using namespace rstd::prelude;
using rstd::alloc::SharedAllocator;
using rstd::bytes::Bytes;
using rstd::io::ReadRange;
using rstd::time::Duration;

namespace vui {
namespace {
auto read_error(const liimage::Error &error) -> ImageReadError {
    switch (error.kind()) {
    case liimage::ErrorKind::InvalidInput:
        return { ImageReadStage::InvalidInput };
    case liimage::ErrorKind::Unsupported:
        return { ImageReadStage::Unsupported };
    case liimage::ErrorKind::Allocation:
    case liimage::ErrorKind::Limit:
        return { ImageReadStage::Limit };
    case liimage::ErrorKind::Io:
        return { ImageReadStage::Io };
    case liimage::ErrorKind::Decode:
        return { ImageReadStage::Decode };
    }
    return { ImageReadStage::Decode };
}

auto decode_limits(const ImageReadOptions &options)
    -> Result<liimage::Limits, ImageReadError> {
    if (!finite(options.density) || options.density <= 0)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    if (!options.max_encoded_bytes || !options.max_working_bytes)
        return Err(ImageReadError { ImageReadStage::Limit });

    const auto platform_limit = Serial(usize::MAX.to_primitive());
    const auto encoded = usize(rstd::min(options.max_encoded_bytes, platform_limit));
    const auto working = usize(rstd::min(options.max_working_bytes, platform_limit));
    const auto png = options.max_png_image_bytes ? usize(rstd::min(options.max_png_image_bytes, platform_limit)) : working;
    return Ok(liimage::Limits { .max_input_bytes = encoded,
                                .max_raster_bytes = working,
                                .max_png_image_bytes = png,
                                .max_working_bytes = working,
                                .max_jpeg_coefficient_bytes = working,
                                .require_jpeg_eof = options.require_jpeg_eof,
                                .account_fixed_working_bytes = true });
}

auto read_limits(Serial input_size, const ImageReadOptions &options)
    -> Result<liimage::Limits, ImageReadError> {
    if (!input_size)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto limits = rstd_try(decode_limits(options));
    if (input_size > limits.max_input_bytes.to_primitive())
        return Err(ImageReadError { ImageReadStage::Limit });
    return Ok(rstd::move(limits));
}

auto decode_memory(usize limit, SharedAllocator upstream) -> Result<SharedAllocator, ImageReadError> {
    using Budget = rstd::alloc::BudgetAllocator<SharedAllocator>;
    auto control = image_allocator(ImageMemoryKind::Control);
    auto budget = rstd_try(Budget::try_make_in(control.clone(), limit, rstd::move(upstream)),
                           Err(ImageReadError { ImageReadStage::Limit }));
    return SharedAllocator::try_make_in(rstd::move(control), rstd::move(budget)).map_err([](auto) {
        return ImageReadError { ImageReadStage::Limit };
    });
}

auto decode_allocators(SharedAllocator working) -> liimage::DecodeAllocators {
    return { rstd::move(working), image_allocator(ImageMemoryKind::Pixels) };
}

auto decode_pixels(liimage::Image source, const ImageDecodeSpec &spec, usize working, bool complete)
    -> Result<ImageData, ImageReadError> {
    const auto &options = spec.options;
    const auto info = source.info();
    const auto width = info.width.to_primitive();
    const auto height = info.height.to_primitive();
    rstd_try(ImageData::validate_dimensions(width, height, options.density),
             Err(ImageReadError { ImageReadStage::Pixels, {}, Some(rstd::move(_e)) }));
    const auto output_size = Serial(width) * height * 4;
    if (output_size > options.max_decoded_bytes || output_size > working.to_primitive())
        return Err(ImageReadError { ImageReadStage::Limit });

    auto decoded = rstd_try(rstd::move(source).materialize_rgba8(), Err(read_error(_e)));
    // Use the decoded samples as sRGB until color-profile conversion is available.
    auto pixels = rstd_try(ImageData::rgba8_srgb_owned(width, height, Bytes::from_vec(rstd::move(decoded).into_bytes()), options.density),
                           Err(ImageReadError { ImageReadStage::Pixels, {}, Some(rstd::move(_e)) }));
    if (complete && spec.raster && spec.raster->mipmaps) {
        if (auto mip = pixels.mipmapped(options.max_decoded_bytes))
            pixels = rstd::move(mip).unwrap();
    }
    return Ok(rstd::move(pixels));
}

auto cover_bounds(Index width, Index height, ImageCoverTarget target) -> ImageCoverTarget {
    if (target.width >= width || target.height >= height)
        return { width, height };

    const auto height_at_target_width = u64(height) * u64(target.width);
    const auto width_at_target_height = u64(width) * u64(target.height);
    if (height_at_target_width >= width_at_target_height)
        return { target.width, height_at_target_width.div_ceil(u64(width)).as_cast<Index>() };
    return { width_at_target_height.div_ceil(u64(height)).as_cast<Index>(), target.height };
}

auto source_dimensions(const liimage::Image &image, const ImageReadOptions &options)
    -> Result<ImageCoverTarget, ImageReadError> {
    const auto info = image.info();
    const auto width = info.width.to_primitive();
    const auto height = info.height.to_primitive();
    if (!width || !height)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    if (options.max_source_pixels && Serial(width) * height > options.max_source_pixels)
        return Err(ImageReadError { ImageReadStage::Limit });
    return Ok(ImageCoverTarget { width, height });
}

auto prepare_frame(liimage::Image image, const ImageDecodeSpec &spec, usize working)
    -> Result<DecodedImage, ImageReadError> {
    const auto [width, height] = rstd_try(source_dimensions(image, spec.options));
    if (spec.raster) {
        if (spec.cover || spec.max_width || spec.max_height || !spec.raster->width || !spec.raster->height ||
            spec.raster->width > width || spec.raster->height > height)
            return Err(ImageReadError { ImageReadStage::InvalidInput });
        if (spec.raster->width != width || spec.raster->height != height)
            image = rstd_try(rstd::move(image).decode_to(u32(spec.raster->width), u32(spec.raster->height), liimage::RasterFilter::MipLinear), Err(read_error(_e)));
    } else {
        ImageCoverTarget bounds { spec.max_width ? spec.max_width : width,
                                  spec.max_height ? spec.max_height : height };
        if (spec.cover) {
            if (!spec.cover->width || !spec.cover->height || spec.max_width || spec.max_height)
                return Err(ImageReadError { ImageReadStage::InvalidInput });
            bounds = cover_bounds(width, height, *spec.cover);
        }
        if (bounds.width != width || bounds.height != height)
            image = rstd_try(rstd::move(image).thumbnail(u32(bounds.width), u32(bounds.height)), Err(read_error(_e)));
    }
    auto pixels = rstd_try(decode_pixels(rstd::move(image), spec, working, true));
    return Ok(DecodedImage { rstd::move(pixels), width, height });
}

auto animation_format(liimage::Format format) -> ImageAnimationFormat {
    switch (format) {
    case liimage::Format::Gif:
        return ImageAnimationFormat::Gif;
    case liimage::Format::Webp:
        return ImageAnimationFormat::Webp;
    case liimage::Format::Jxl:
        return ImageAnimationFormat::Jxl;
    default:
        return ImageAnimationFormat::Unknown;
    }
}

struct OpenedImage {
    liimage::Image image;
    usize working;
};

template <class Source>
auto open_image(Source &&source, Serial input_size, const ImageDecodeSpec &spec, SharedAllocator working)
    -> Result<OpenedImage, ImageReadError> {
    auto limits = rstd_try(read_limits(input_size, spec.options));
    limits.allow_gif_first_frame = spec.allow_gif_first_frame;
    auto budget = rstd_try(decode_memory(limits.max_working_bytes, rstd::move(working)));
    auto image = rstd_try(liimage::Image::open(rstd::forward<Source>(source), limits, decode_allocators(rstd::move(budget))),
                          Err(read_error(_e)));
    return Ok(OpenedImage { rstd::move(image), limits.max_working_bytes });
}

template <class Source>
auto decode_image(Source &&source, Serial input_size, const ImageDecodeSpec &spec, SharedAllocator working)
    -> Result<DecodedImage, ImageReadError> {
    auto opened = rstd_try(open_image(rstd::forward<Source>(source), input_size, spec, rstd::move(working)));
    auto result = rstd_try(prepare_frame(rstd::move(opened.image), spec, opened.working));
    if (spec.compress_texture)
        result.compress_texture();
    return Ok(rstd::move(result));
}
} // namespace

struct PreparedImage::State {
    Bytes input;
    ImageReadOptions options;
    Option<OpenedImage> opened;
    ImageCoverTarget dimensions;
};

PreparedImage::PreparedImage(Storage state) : state_(Some(rstd::move(state))) {}
PreparedImage::PreparedImage(PreparedImage &&other) noexcept : state_(other.state_.take()) {}
auto PreparedImage::operator=(PreparedImage &&other) noexcept -> PreparedImage & {
    if (this != &other)
        state_ = other.state_.take();
    return *this;
}
PreparedImage::~PreparedImage() = default;

auto PreparedImage::open(Bytes bytes, const ImageDecodeSpec &spec, SharedAllocator working)
    -> Result<PreparedImage, ImageReadError> {
    if (spec.max_width || spec.max_height || spec.cover || spec.raster || spec.compress_texture)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto state = rstd_try(Storage::try_make_in(image_allocator(ImageMemoryKind::Control),
                                               State { rstd::move(bytes), spec.options }),
                          Err(ImageReadError { ImageReadStage::Limit }));
    auto opened = rstd_try(open_image(state->input.as_slice(), state->input.len().to_primitive(), spec, rstd::move(working)));
    state->dimensions = rstd_try(source_dimensions(opened.image, spec.options));
    state->opened = Some(rstd::move(opened));
    return Ok(PreparedImage(rstd::move(state)));
}

auto PreparedImage::dimensions() const -> ImageCoverTarget {
    return state_ ? (*state_)->dimensions : ImageCoverTarget {};
}

auto PreparedImage::decode(ImageRasterSpec raster) && -> Result<DecodedImage, ImageReadError> {
    if (!state_)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto state = state_.take().unwrap();
    return prepare_frame(rstd::move(state->opened->image), { .options = state->options, .raster = Some(raster) }, state->opened->working);
}

auto PreparedImage::finish() && -> Result<empty, ImageReadError> {
    if (!state_)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto state = state_.take().unwrap();
    auto region = rstd_try(rstd::move(state->opened->image).region(), Err(read_error(_e)));
    rstd_try(region.finish(), Err(read_error(_e)));
    return Ok(empty {});
}

struct IncrementalImageReader::State {
    ImageDecodeSpec spec;
    usize working;
    liimage::IncrementalDecoder decoder;
    bool discard {};
};

IncrementalImageReader::IncrementalImageReader(Storage state) : state_(Some(rstd::move(state))) {}
IncrementalImageReader::IncrementalImageReader(IncrementalImageReader &&other) noexcept : state_(other.state_.take()) {}
auto IncrementalImageReader::operator=(IncrementalImageReader &&other) noexcept -> IncrementalImageReader & {
    if (this != &other)
        state_ = other.state_.take();
    return *this;
}
IncrementalImageReader::~IncrementalImageReader() = default;

auto IncrementalImageReader::make(const ImageDecodeSpec &spec, SharedAllocator working, bool defer_raster)
    -> Result<IncrementalImageReader, ImageReadError> {
    // Resizing may require codec-native downsampling to stay within the decode budget.
    if (spec.max_width || spec.max_height || spec.cover || spec.raster)
        return Err(ImageReadError { ImageReadStage::Unsupported });
    auto limits = rstd_try(decode_limits(spec.options));
    auto pixels = rstd::min(spec.options.max_decoded_bytes, Serial(limits.max_working_bytes.to_primitive())) / 4;
    if (spec.options.max_source_pixels)
        pixels = rstd::min(pixels, spec.options.max_source_pixels);
    limits.max_raster_bytes = usize(pixels * 4);
    auto budget = rstd_try(decode_memory(limits.max_working_bytes, rstd::move(working)));
    auto decoder = rstd_try(liimage::IncrementalDecoder::make(limits, decode_allocators(rstd::move(budget)), defer_raster),
                            Err(read_error(_e)));
    auto state = rstd_try(Storage::try_make_in(image_allocator(ImageMemoryKind::Control),
                                               State { spec, limits.max_working_bytes, rstd::move(decoder) }),
                          Err(ImageReadError { ImageReadStage::Limit }));
    return Ok(IncrementalImageReader(rstd::move(state)));
}

auto IncrementalImageReader::select_raster(Option<ImageRasterSpec> raster) -> Result<empty, ImageReadError> {
    if (!state_)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto &state = **state_;
    Option<liimage::RasterSize> size;
    if (raster)
        size = Some(liimage::RasterSize { u32(raster->width), u32(raster->height) });
    rstd_try(state.decoder.select_raster(size), Err(read_error(_e)));
    state.spec.raster = raster;
    state.discard = !raster;
    return Ok(empty {});
}

auto IncrementalImageReader::advance(slice<u8> prefix, bool final) -> Result<IncrementalImageUpdate, ImageReadError> {
    if (!state_)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto state = state_.take().unwrap();
    auto update = rstd_try(state->decoder.advance(prefix, final), Err(read_error(_e)));
    IncrementalImageUpdate result;
    result.awaiting_raster = update.awaiting_raster;
    result.validated = update.complete && state->discard;
    if (update.info) {
        result.intrinsic_width = update.info->width.to_primitive();
        result.intrinsic_height = update.info->height.to_primitive();
        if (state->spec.options.max_source_pixels &&
            Serial(result.intrinsic_width) * result.intrinsic_height > state->spec.options.max_source_pixels)
            return Err(ImageReadError { ImageReadStage::Limit });
    }
    if (update.frame) {
        auto pixels = rstd_try(decode_pixels(update.frame.take().unwrap(), state->spec, state->working, update.complete));
        result.frame = Some(DecodedImage { rstd::move(pixels), result.intrinsic_width, result.intrinsic_height });
        if (update.complete && state->spec.compress_texture)
            result.frame->compress_texture();
        result.x = update.dirty.x.to_primitive();
        result.y = update.dirty.y.to_primitive();
        result.width = update.dirty.width.to_primitive();
        result.height = update.dirty.height.to_primitive();
    }
    result.complete = update.complete;
    if (!result.complete)
        state_ = Some(rstd::move(state));
    return Ok(rstd::move(result));
}

struct ImageAnimation::State {
    Bytes bytes;
    Option<ReadRange> range;
    ImageDecodeSpec spec;
    SharedAllocator memory;
    liimage::Limits limits;
    ImageAnimationLoop loop;
    ImageAnimationCache cache;
    Option<liimage::Animation> animation;
    usize position {};
    u32 plays_completed {};
    bool ended {};

    auto start() -> Result<empty, ImageReadError> {
        auto opened = range ? liimage::Animation::open(range->reader(), limits, decode_allocators(memory.clone()))
                            : liimage::Animation::open(bytes.as_slice(), limits, decode_allocators(memory.clone()));
        if (opened.is_err())
            return Err(read_error(opened.unwrap_err()));
        animation = Some(rstd::move(opened).unwrap());
        position = usize();
        return Ok(empty {});
    }

    void finish_play(u32 total) {
        ended = position <= usize(1) ||
                (loop != ImageAnimationLoop::Repeat && total != u32() && ++plays_completed >= total);
        position = usize();
    }

    auto cached(usize index, Option<u32> &end) -> Option<DecodedAnimationFrame> {
        auto frame = cache.frame(index, end);
        if (frame || end) {
            animation = None();
            if (frame)
                position = index + usize(1);
            if (end)
                finish_play(*end);
        }
        return frame;
    }

    auto next_cached() -> Option<DecodedAnimationFrame> {
        while (!ended) {
            Option<u32> end;
            auto frame = cached(position, end);
            if (frame || !end)
                return frame;
        }
        return None();
    }

    auto read_at(usize index) -> Result<Option<DecodedAnimationFrame>, ImageReadError> {
        Option<u32> end;
        auto hit = cached(index, end);
        if (hit || end)
            return Ok(rstd::move(hit));
        if (index < position)
            animation = None();
        if (!animation)
            rstd_try(start());
        for (;;) {
            auto decoded = rstd_try(animation->next_frame(), Err(read_error(_e)));
            if (!decoded) {
                const auto loops = animation->loop_count();
                cache.complete(position, loops);
                animation = None();
                finish_play(loops);
                return Ok(None<DecodedAnimationFrame>());
            }
            auto frame = decoded.take().unwrap();
            const auto format = animation_format(frame.image.info().format);
            auto prepared = rstd_try(prepare_frame(rstd::move(frame.image), spec, limits.max_working_bytes));
            DecodedAnimationFrame result { rstd::move(prepared),
                                           Duration::from_millis(u64(frame.delay_ms.to_primitive())),
                                           format };
            cache.append(position, result);
            if (position++ == index)
                return Ok(Some(rstd::move(result)));
        }
    }

    auto next() -> Result<Option<DecodedAnimationFrame>, ImageReadError> {
        while (!ended) {
            auto result = rstd_try(read_at(position));
            if (result)
                return Ok(rstd::move(result));
        }
        return Ok(None<DecodedAnimationFrame>());
    }
};

ImageAnimation::ImageAnimation(Storage state) : state_(Some(rstd::move(state))) {}
ImageAnimation::ImageAnimation(ImageAnimation &&other) noexcept
    : state_(other.state_.take()), failed_(other.failed_) {}

auto ImageAnimation::operator=(ImageAnimation &&other) noexcept -> ImageAnimation & {
    if (this != &other) {
        state_ = other.state_.take();
        failed_ = other.failed_;
    }
    return *this;
}

ImageAnimation::~ImageAnimation() = default;

auto ImageAnimation::open(Bytes source, const ImageDecodeSpec &spec, SharedAllocator memory, ImageAnimationLoop loop,
                          ImageAnimationCache cache)
    -> Result<ImageAnimation, ImageReadError> {
    auto limits = rstd_try(read_limits(source.len().to_primitive(), spec.options));
    auto budget = rstd_try(decode_memory(limits.max_working_bytes, rstd::move(memory)));
    auto state = rstd_try(Storage::try_make_in(image_allocator(ImageMemoryKind::Control),
                                               State { rstd::move(source), {}, spec, rstd::move(budget), limits, loop, rstd::move(cache) }),
                          Err(ImageReadError { ImageReadStage::Limit }));
    if (!state->cache.bind(spec))
        rstd_try(state->start());
    return Ok(ImageAnimation(rstd::move(state)));
}

auto ImageAnimation::open(ReadRange source, const ImageDecodeSpec &spec, SharedAllocator memory, ImageAnimationLoop loop,
                          ImageAnimationCache cache)
    -> Result<ImageAnimation, ImageReadError> {
    auto limits = rstd_try(read_limits(source.len().to_primitive(), spec.options));
    auto budget = rstd_try(decode_memory(limits.max_working_bytes, rstd::move(memory)));
    auto state = rstd_try(Storage::try_make_in(image_allocator(ImageMemoryKind::Control),
                                               State { {}, Some(rstd::move(source)), spec, rstd::move(budget), limits, loop, rstd::move(cache) }),
                          Err(ImageReadError { ImageReadStage::Limit }));
    if (!state->cache.bind(spec))
        rstd_try(state->start());
    return Ok(ImageAnimation(rstd::move(state)));
}

auto ImageAnimation::seek_frame(usize index) -> Result<DecodedAnimationFrame, ImageReadError> {
    if (!state_)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto &state = **state_;
    state.plays_completed = u32();
    state.ended = false;
    auto frame = state.read_at(index);
    if (frame.is_err()) {
        failed_ = true;
        state_ = None();
        return Err(rstd::move(frame).unwrap_err());
    }
    if (!*frame) {
        state.ended = true;
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    }
    return Ok(rstd::move(frame).unwrap().unwrap());
}

auto ImageAnimation::next_cached() -> Option<DecodedAnimationFrame> {
    return state_ ? (*state_)->next_cached() : None<DecodedAnimationFrame>();
}

auto ImageAnimation::next() -> Result<Option<DecodedAnimationFrame>, ImageReadError> {
    if (!state_) {
        if (failed_)
            return Err(ImageReadError { ImageReadStage::InvalidInput });
        return Ok(None<DecodedAnimationFrame>());
    }
    auto frame = (*state_)->next();
    failed_ = frame.is_err();
    if (failed_)
        state_ = None();
    return frame;
}

auto ImageReader::read(slice<unsigned char> bytes) const -> Result<ImageData, ImageReadError> {
    auto input = slice<u8>::from_raw_parts(reinterpret_cast<const rstd::byte *>(bytes.as_raw_ptr()), bytes.len());
    const ImageDecodeSpec spec { .options = options_, .allow_gif_first_frame = true };
    auto frame = rstd_try(decode_image(input, bytes.len().to_primitive(), spec, image_allocator(ImageMemoryKind::Decode)));
    return Ok(rstd::move(frame.image));
}

auto ImageReader::decode_frame(Bytes bytes, const ImageDecodeSpec &spec, SharedAllocator working)
    -> Result<DecodedImage, ImageReadError> {
    return decode_image(bytes.as_slice(), bytes.len().to_primitive(), spec, rstd::move(working));
}

auto ImageReader::decode_frame(ReadRange input, const ImageDecodeSpec &spec, SharedAllocator working)
    -> Result<DecodedImage, ImageReadError> {
    const auto size = input.len().to_primitive();
    return decode_image(rstd::move(input), size, spec, rstd::move(working));
}

auto ImageReader::read(ref<rstd::path::Path> path) const -> Result<ImageData, ImageReadError> {
    auto file = rstd_try(rstd::fs::File::open(path), Err(ImageReadError { ImageReadStage::Io, Some(rstd::move(_e)) }));
    const auto metadata = rstd_try(file.metadata(), Err(ImageReadError { ImageReadStage::Io, Some(rstd::move(_e)) }));
    if (!metadata.is_file())
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    auto owner = rstd_try(rstd::io::SharedReadAt::try_make_in(image_allocator(ImageMemoryKind::Control), rstd::move(file)),
                          Err(ImageReadError { ImageReadStage::Limit }));
    auto range = rstd_try(ReadRange::make(rstd::move(owner), u64(), metadata.len()),
                          Err(ImageReadError { ImageReadStage::Io, Some(rstd::move(_e)) }));
    auto frame = rstd_try(decode_frame(rstd::move(range), { .options = options_, .allow_gif_first_frame = true }));
    return Ok(rstd::move(frame.image));
}
} // namespace vui
#endif
