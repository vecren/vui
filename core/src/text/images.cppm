export module vui:text.images;
import :text.types;
import :image.types;
import :memory;
using namespace rstd::prelude;

export namespace vui {
struct TextInlineImage {
    ImageData image;
    Rect source;
    Color tint { 1, 1, 1, 1 };
    ImageSampling sampling { ImageSampling::Linear };
    ImageBlend blend { ImageBlend::SourceOver };
    // Align the image's painted edges to physical pixels without changing its layout box or sampling.
    bool snap_to_pixel {};
    auto valid() const -> bool {
        return image.valid_source(source) && source.width > 0 && source.height > 0 && tint.valid() &&
               (sampling == ImageSampling::Nearest || sampling == ImageSampling::Linear) && vui::valid(blend);
    }
    auto operator==(const TextInlineImage &other) const -> bool {
        return image == other.image && source == other.source && tint == other.tint && sampling == other.sampling &&
               blend == other.blend && snap_to_pixel == other.snap_to_pixel;
    }
};
struct TextInlineImagePlacement {
    Index image;
    Rect destination;
};
class TextInlineImages {
    struct Data {
        TextInlineObjects objects;
        MemoryVector<TextInlineImage> images;
        MemoryVector<Option<Index>> slots;
        Data(TextInlineObjects objects, MemoryVector<TextInlineImage> images, MemoryVector<Option<Index>> slots)
            : objects(rstd::move(objects)), images(rstd::move(images)), slots(rstd::move(slots)) {}
    };
    Option<rstd::sync::Arc<Data>> data_;
    TextInlineImages(TextInlineObjects objects, MemoryVector<TextInlineImage> images, MemoryVector<Option<Index>> slots = {})
        : data_(Some(rstd::sync::Arc<Data>::make_in(memory_allocator(MemoryKind::Text), rstd::move(objects),
                                                    rstd::move(images), rstd::move(slots)))) {}

  public:
    TextInlineImages() = default;
    TextInlineImages(const TextInlineImages &other)
        : data_(other.data_.is_some() ? Some(other.data_->clone()) : None<rstd::sync::Arc<Data>>()) {}
    auto operator=(const TextInlineImages &other) -> TextInlineImages & {
        if (this != &other)
            data_ = other.data_.is_some() ? Some(other.data_->clone()) : None<rstd::sync::Arc<Data>>();
        return *this;
    }
    TextInlineImages(TextInlineImages &&) = default;
    auto operator=(TextInlineImages &&) -> TextInlineImages & = default;
    static auto create(TextInlineObjects objects, slice<TextInlineImage> images)
        -> Result<TextInlineImages, TextError> {
        if (objects.objects().len() != images.len())
            return Err(TextError::InvalidValue);
        auto checked = MemoryVector<TextInlineImage>::with_capacity_in(images.len(), memory_allocator(MemoryKind::Text));
        for (const auto &image : images) {
            if (!image.valid())
                return Err(TextError::InvalidValue);
            checked.push(TextInlineImage(image));
        }
        if (images.is_empty())
            return Ok(TextInlineImages {});
        return Ok(TextInlineImages(rstd::move(objects), rstd::move(checked)));
    }
    // Empty frames still participate in layout but have no drawing operation.
    static auto create_pending(TextInlineObjects objects, slice<Option<TextInlineImage>> frames)
        -> Result<TextInlineImages, TextError> {
        if (objects.objects().len() != frames.len())
            return Err(TextError::InvalidValue);
        MemoryVector<TextInlineImage> images(memory_allocator(MemoryKind::Text));
        auto slots = MemoryVector<Option<Index>>::with_capacity_in(frames.len(), memory_allocator(MemoryKind::Text));
        bool pending {};
        for (const auto &frame : frames) {
            if (!frame) {
                slots.push(None());
                pending = true;
                continue;
            }
            if (!frame->valid())
                return Err(TextError::InvalidValue);
            slots.push(Some(static_cast<Index>(images.len().to_primitive())));
            images.push(TextInlineImage(*frame));
        }
        if (frames.is_empty())
            return Ok(TextInlineImages {});
        if (!pending)
            slots.clear();
        return Ok(TextInlineImages(rstd::move(objects), rstd::move(images), rstd::move(slots)));
    }
    auto images() const -> slice<TextInlineImage> {
        return data_.is_some() ? (*data_)->images.as_slice() : slice<TextInlineImage> {};
    }
    auto objects() const -> TextInlineObjects {
        return data_.is_some() ? TextInlineObjects((*data_)->objects) : TextInlineObjects {};
    }
    auto matches(ref<str> text) const -> bool { return data_.is_none() || (*data_)->objects.matches(text); }
    auto placements(const TextLayout &layout, Point origin = {}) const
        -> Result<Vec<TextInlineImagePlacement>, TextError> {
        if (!matches(layout.text()) || objects() != layout.inline_objects() || !finite(origin.x) || !finite(origin.y))
            return Err(TextError::InvalidValue);
        Vec<TextInlineImagePlacement> result;
        for (const auto &box : layout.inline_boxes()) {
            auto image = data_ && !(*data_)->slots.is_empty() ? (*data_)->slots[usize(box.object)] : Some(Index(box.object));
            if (!image)
                continue;
            Rect bounds { box.ink.x + origin.x, box.ink.y + origin.y, box.ink.width, box.ink.height };
            if (!bounds.valid())
                return Err(TextError::InvalidValue);
            result.push(TextInlineImagePlacement { *image, bounds });
        }
        return Ok(rstd::move(result));
    }
    auto operator==(const TextInlineImages &other) const -> bool {
        if (data_.is_none() || other.data_.is_none())
            return data_.is_none() && other.data_.is_none();
        return rstd::sync::Arc<Data>::ptr_eq(*data_, *other.data_) ||
               (objects() == other.objects() && images() == other.images() && (*data_)->slots.as_slice() == (*other.data_)->slots.as_slice());
    }
};
} // namespace vui
