export module vui:image.reader;
import :types;
import rstd;
using namespace rstd::prelude;

export namespace vui {
enum class UnmarkedImageColor { Reject,
                                AssumeSrgb };
enum class ImageReadStage { Io,
                            InvalidInput,
                            Unsupported,
                            Color,
                            Limit,
                            Decode,
                            Pixels,
                            Cancelled };
struct ImageReadError {
    ImageReadStage stage;
    Option<rstd::io::error::Error> io;
    Option<ImageError> pixels;
};
struct ImageReadOptions {
    Scalar density { 1 };
    UnmarkedImageColor unmarked_color { UnmarkedImageColor::Reject };
    Serial max_encoded_bytes { 32 * 1024 * 1024 };
    Serial max_decoded_bytes { 64 * 1024 * 1024 };
    Serial max_working_bytes { 128 * 1024 * 1024 };
    // Zero leaves the source pixel count unbounded before resizing.
    Serial max_source_pixels {};
    // Total inflated scanline bytes, including filter bytes. Zero uses max_working_bytes.
    Serial max_png_image_bytes {};
    // When false, ignore trailing bytes after a complete JPEG end-of-image marker.
    bool require_jpeg_eof { true };
    auto operator==(const ImageReadOptions &) const -> bool = default;
};
struct ImageCoverTarget {
    Index width {}, height {};
    auto operator==(const ImageCoverTarget &) const -> bool = default;
};
struct ImageDecodeSpec {
    ImageReadOptions options;
    // Zero leaves the corresponding axis unbounded. Decoding never enlarges the input.
    Index max_width {}, max_height {};
    bool allow_gif_first_frame {};
    // Specify two positive dimensions in physical pixels, in place of max_width and max_height.
    // Covers the target without cropping, retaining the original size if the source is smaller.
    Option<ImageCoverTarget> cover;
    // Compress decoded images and retained animation frames after scaling. Streaming frames stay RGBA.
    bool compress_texture {};
    // Exact physical output size for a display raster, exclusive with cover and bounds.
    Option<ImageRasterSpec> raster;
    auto operator==(const ImageDecodeSpec &) const -> bool = default;
};
struct DecodedImage {
    ImageData image;
    Index intrinsic_width, intrinsic_height;

    void compress_texture() {
        if (auto packed = image.compressed())
            image = rstd::move(packed).unwrap();
    }
};
struct ImageDecoder {
    template <class Self, class Delegate = void>
    struct Api {
        using Trait = ImageDecoder;
        auto decode(rstd::bytes::Bytes bytes, const ImageDecodeSpec &spec) const -> Result<ImageData, ImageReadError> {
            return rstd::trait_call<0>(this, rstd::move(bytes), spec);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::decode>;
};
#if !(defined(__wasm32__) && __is_target_os(unknown))
class PreparedImage {
    struct State;
    using Storage = ::alloc::boxed::Box<State, rstd::alloc::SharedAllocator>;
    Option<Storage> state_;
    explicit PreparedImage(Storage state);

  public:
    PreparedImage(PreparedImage &&other) noexcept;
    auto operator=(PreparedImage &&other) noexcept -> PreparedImage &;
    ~PreparedImage();
    static auto open(rstd::bytes::Bytes bytes, const ImageDecodeSpec &spec,
                     rstd::alloc::SharedAllocator working = image_allocator(ImageMemoryKind::Decode))
        -> Result<PreparedImage, ImageReadError>;
    auto dimensions() const -> ImageCoverTarget;
    auto decode(ImageRasterSpec raster) && -> Result<DecodedImage, ImageReadError>;
    auto finish() && -> Result<empty, ImageReadError>;
};

struct IncrementalImageUpdate {
    Index intrinsic_width {}, intrinsic_height {};
    Option<DecodedImage> frame;
    Index x {}, y {}, width {}, height {};
    bool complete {};
    bool awaiting_raster {};
    bool validated {};
};

class IncrementalImageReader {
    struct State;
    using Storage = ::alloc::boxed::Box<State, rstd::alloc::SharedAllocator>;
    Option<Storage> state_;
    explicit IncrementalImageReader(Storage state);

  public:
    IncrementalImageReader(IncrementalImageReader &&other) noexcept;
    auto operator=(IncrementalImageReader &&other) noexcept -> IncrementalImageReader &;
    ~IncrementalImageReader();

    static auto make(const ImageDecodeSpec &spec,
                     rstd::alloc::SharedAllocator working = image_allocator(ImageMemoryKind::Decode),
                     bool defer_raster = false)
        -> Result<IncrementalImageReader, ImageReadError>;
    auto select_raster(Option<ImageRasterSpec> raster) -> Result<empty, ImageReadError>;
    // Supply the entire growing prefix. Frames own their pixels and may outlive the reader.
    auto advance(slice<u8> prefix, bool final) -> Result<IncrementalImageUpdate, ImageReadError>;
};

class ImageReader {
    ImageReadOptions options_;

  public:
    explicit ImageReader(ImageReadOptions options = {}) : options_(options) {}
    auto read(slice<unsigned char> bytes) const -> Result<ImageData, ImageReadError>;
    auto read(ref<rstd::path::Path> path) const -> Result<ImageData, ImageReadError>;
    static auto decode_frame(rstd::bytes::Bytes bytes, const ImageDecodeSpec &spec,
                             rstd::alloc::SharedAllocator working = image_allocator(ImageMemoryKind::Decode))
        -> Result<DecodedImage, ImageReadError>;
    static auto decode_frame(rstd::io::ReadRange input, const ImageDecodeSpec &spec,
                             rstd::alloc::SharedAllocator working = image_allocator(ImageMemoryKind::Decode))
        -> Result<DecodedImage, ImageReadError>;
};
#endif
} // namespace vui
