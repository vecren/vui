module;
#include <rstd/macro.hpp>

module vui.image;
import :animation;
import :reader;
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

auto read_limits(Serial input_size, const ImageReadOptions &options)
    -> Result<liimage::Limits, ImageReadError> {
    if (!finite(options.density) || options.density <= 0 || input_size == 0)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    if (input_size > options.max_encoded_bytes || input_size > 0x7fffffff || !options.max_working_bytes)
        return Err(ImageReadError { ImageReadStage::Limit });

    const auto platform_limit = Serial(usize::MAX.to_primitive());
    const auto encoded = usize(rstd::min(options.max_encoded_bytes, platform_limit));
    const auto working = usize(rstd::min(options.max_working_bytes, platform_limit));
    return Ok(liimage::Limits { .max_input_bytes = encoded,
                                .max_raster_bytes = working,
                                .max_png_image_bytes = working,
                                .max_working_bytes = working,
                                .max_jpeg_coefficient_bytes = working,
                                .require_jpeg_eof = true,
                                .png_jpeg_only = true,
                                .account_fixed_working_bytes = true });
}

auto read_animation_limits(Serial input_size, const ImageReadOptions &options)
    -> Result<liimage::Limits, ImageReadError> {
    auto limits = rstd_try(read_limits(input_size, options));
    limits.png_jpeg_only = false;
    limits.max_raster_bytes = rstd::cmp::min(limits.max_raster_bytes, usize(4 * image_max_pixels));
    return Ok(limits);
}

auto animation_memory(usize limit, SharedAllocator upstream) -> Result<SharedAllocator, ImageReadError> {
    using Budget = rstd::alloc::BudgetAllocator<SharedAllocator>;
    auto budget = rstd_try(Budget::try_make(limit, rstd::move(upstream)),
                           Err(ImageReadError { ImageReadStage::Limit }));
    return SharedAllocator::try_make(rstd::move(budget)).map_err([](auto) {
        return ImageReadError { ImageReadStage::Limit };
    });
}

auto validate_color(const liimage::ImageInfo &info, const ImageReadOptions &options)
    -> Result<empty, ImageReadError> {
    const auto &metadata = info.metadata;
    if (info.pixel_format == licolor::PixelFormat::Cmyk8 || metadata.animated || metadata.has_icc_profile ||
        (metadata.has_gamma_or_chromaticities && !metadata.srgb))
        return Err(ImageReadError { ImageReadStage::Unsupported });
    if (!metadata.srgb && options.unmarked_color != UnmarkedImageColor::AssumeSrgb)
        return Err(ImageReadError { ImageReadStage::Color });
    return Ok(empty {});
}

auto decode_pixels(liimage::Image source, const ImageReadOptions &options, usize working)
    -> Result<ImageData, ImageReadError> {
    const auto info = source.info();
    const auto width = info.width.to_primitive();
    const auto height = info.height.to_primitive();
    rstd_try(ImageData::validate_dimensions(width, height, options.density),
             Err(ImageReadError { ImageReadStage::Pixels, {}, Some(rstd::move(_e)) }));
    const auto output_size = Serial(width) * height * 4;
    if (output_size > options.max_decoded_bytes || output_size > working.to_primitive() / 2)
        return Err(ImageReadError { ImageReadStage::Limit });

    auto decoded = rstd_try(rstd::move(source).materialize_rgba8(), Err(read_error(_e)));
    const auto pixels = decoded.bytes();
    auto rgba = slice<unsigned char>::from_raw_parts(reinterpret_cast<const unsigned char *>(pixels.as_raw_ptr()), pixels.len());
    return ImageData::rgba8_srgb(width, height, rgba, options.density)
        .map_err([](auto error) {
            return ImageReadError { ImageReadStage::Pixels, {}, Some(error) };
        });
}

auto prepare_thumbnail(liimage::Image image, const ImageDecodeSpec &spec, usize working)
    -> Result<DecodedImage, ImageReadError> {
    const auto info = image.info();
    const auto width = info.width.to_primitive();
    const auto height = info.height.to_primitive();
    if (!width || !height)
        return Err(ImageReadError { ImageReadStage::InvalidInput });
    if (Serial(width) * height > image_max_pixels)
        return Err(ImageReadError { ImageReadStage::Limit });

    if (spec.max_width || spec.max_height)
        image = rstd_try(rstd::move(image).thumbnail(u32(spec.max_width ? spec.max_width : width),
                                                     u32(spec.max_height ? spec.max_height : height)),
                         Err(read_error(_e)));
    auto pixels = rstd_try(decode_pixels(rstd::move(image), spec.options, working));
    return Ok(DecodedImage { rstd::move(pixels), width, height });
}

template <class Source>
auto decode_thumbnail(Source &&source, Serial input_size, const ImageDecodeSpec &spec)
    -> Result<DecodedImage, ImageReadError> {
    auto limits = rstd_try(read_limits(input_size, spec.options));
    limits.png_jpeg_only = false;
    limits.allow_gif_first_frame = false;
    auto image = rstd_try(liimage::Image::open(rstd::forward<Source>(source), limits), Err(read_error(_e)));
    rstd_try(validate_color(image.info(), spec.options));
    return prepare_thumbnail(rstd::move(image), spec, limits.max_working_bytes);
}
} // namespace

struct ImageAnimation::State {
    Bytes bytes;
    Option<ReadRange> range;
    ImageDecodeSpec spec;
    SharedAllocator memory;
    liimage::Limits limits;
    ImageAnimationLoop loop;
    Option<liimage::Animation> animation;
    unsigned frames_this_play {};
    u32 plays_completed {};

    auto start() -> Result<empty, ImageReadError> {
        auto opened = range ? liimage::Animation::open(range->reader(), limits, memory.clone())
                            : liimage::Animation::open(bytes.as_slice(), limits, memory.clone());
        if (opened.is_err())
            return Err(read_error(opened.unwrap_err()));
        const auto info = opened->info();
        if (u64(info.width.to_primitive()) * u64(info.height.to_primitive()) > u64(image_max_pixels))
            return Err(ImageReadError { ImageReadStage::Limit });
        if (!info.metadata.srgb && spec.options.unmarked_color != UnmarkedImageColor::AssumeSrgb)
            return Err(ImageReadError { ImageReadStage::Color });
        animation = Some(rstd::move(opened).unwrap());
        frames_this_play = 0;
        return Ok(empty {});
    }

    auto next() -> Result<Option<DecodedAnimationFrame>, ImageReadError> {
        auto decoded = rstd_try(animation->next_frame(), Err(read_error(_e)));
        if (!decoded) {
            const auto total = animation->loop_count();
            const auto repeat = frames_this_play > 1 &&
                                (loop == ImageAnimationLoop::Repeat || total == u32() || ++plays_completed < total);
            animation = None();
            if (!repeat)
                return Ok(None<DecodedAnimationFrame>());
            rstd_try(start());
            decoded = rstd_try(animation->next_frame(), Err(read_error(_e)));
            if (!decoded)
                return Err(ImageReadError { ImageReadStage::Decode });
        }
        auto frame = decoded.take().unwrap();
        auto prepared = rstd_try(prepare_thumbnail(rstd::move(frame.image), spec, limits.max_working_bytes));
        if (frames_this_play < 2)
            ++frames_this_play;
        return Ok(Some(DecodedAnimationFrame {
            rstd::move(prepared),
            Duration::from_millis(u64(frame.delay_ms.to_primitive())) }));
    }
};

ImageAnimation::ImageAnimation(Box<State> state) : state_(Some(rstd::move(state))) {}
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

auto ImageAnimation::open(Bytes source, const ImageDecodeSpec &spec, SharedAllocator memory, ImageAnimationLoop loop)
    -> Result<ImageAnimation, ImageReadError> {
    auto limits = rstd_try(read_animation_limits(source.len().to_primitive(), spec.options));
    auto budget = rstd_try(animation_memory(limits.max_working_bytes, rstd::move(memory)));
    auto state = rstd_try(Box<State>::try_make(State { rstd::move(source), {}, spec, rstd::move(budget), limits, loop }),
                          Err(ImageReadError { ImageReadStage::Limit }));
    rstd_try(state->start());
    return Ok(ImageAnimation(rstd::move(state)));
}

auto ImageAnimation::open(ReadRange source, const ImageDecodeSpec &spec, SharedAllocator memory, ImageAnimationLoop loop)
    -> Result<ImageAnimation, ImageReadError> {
    auto limits = rstd_try(read_animation_limits(source.len().to_primitive(), spec.options));
    auto budget = rstd_try(animation_memory(limits.max_working_bytes, rstd::move(memory)));
    auto state = rstd_try(Box<State>::try_make(State { {}, Some(rstd::move(source)), spec, rstd::move(budget), limits, loop }),
                          Err(ImageReadError { ImageReadStage::Limit }));
    rstd_try(state->start());
    return Ok(ImageAnimation(rstd::move(state)));
}

auto ImageAnimation::next() -> Result<Option<DecodedAnimationFrame>, ImageReadError> {
    if (!state_) {
        if (failed_)
            return Err(ImageReadError { ImageReadStage::InvalidInput });
        return Ok(None<DecodedAnimationFrame>());
    }
    auto frame = (*state_)->next();
    failed_ = frame.is_err();
    if (failed_ || !*frame)
        state_ = None();
    return frame;
}

auto ImageReader::read(slice<unsigned char> bytes) const -> Result<ImageData, ImageReadError> {
    const auto limits = rstd_try(read_limits(bytes.len().to_primitive(), options_));
    auto input = slice<u8>::from_raw_parts(reinterpret_cast<const rstd::byte *>(bytes.as_raw_ptr()), bytes.len());
    auto source = rstd_try(liimage::Image::open(input, limits), Err(read_error(_e)));
    rstd_try(validate_color(source.info(), options_));
    return decode_pixels(rstd::move(source), options_, limits.max_working_bytes);
}

auto ImageReader::decode_frame(rstd::bytes::Bytes bytes, const ImageDecodeSpec &spec)
    -> Result<DecodedImage, ImageReadError> {
    return decode_thumbnail(bytes.as_slice(), bytes.len().to_primitive(), spec);
}

auto ImageReader::decode_frame(rstd::io::ReadRange input, const ImageDecodeSpec &spec)
    -> Result<DecodedImage, ImageReadError> {
    return decode_thumbnail(rstd::move(input), input.len().to_primitive(), spec);
}

auto ImageReader::read(ref<rstd::path::Path> path) const -> Result<ImageData, ImageReadError> {
    auto file = rstd_try(rstd::fs::File::open(path), Err(ImageReadError { ImageReadStage::Io, Some(rstd::move(_e)) }));
    Vec<unsigned char> bytes;
    rstd::byte chunk[4096] {};
    while (true) {
        auto count =
            rstd_try(file.read(rstd::as_u8_slice_mut(mut_ref<rstd::byte[]>::from_raw_parts(chunk, usize(4096)))),
                     Err(ImageReadError { ImageReadStage::Io, Some(rstd::move(_e)) }));
        if (count == usize())
            break;
        if (bytes.len().to_primitive() > options_.max_encoded_bytes ||
            count.to_primitive() > options_.max_encoded_bytes - bytes.len().to_primitive())
            return Err(ImageReadError { ImageReadStage::Limit });
        bytes.extend_from_slice(reinterpret_cast<const unsigned char *>(chunk), count);
    }
    return this->read(bytes.as_slice());
}
} // namespace vui
