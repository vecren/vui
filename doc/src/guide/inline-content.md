# Inline components in rich text

Enable the `rich-text` feature and import `vui.rich_text`. Mark a span
with a content ID and give it a nonempty, plain text label.

```html
<p>Track <span data-vui-inline="issue">#128</span> or
<span data-vui-inline="issue">#96</span>.</p>
```

Pass the HTML to `RichTextDocument::from_html`. Keep the resulting document
while the text is unchanged. Resolve IDs during each composition that
needs a new view of the document.

```cpp
namespace cx = vui::compose;
RichTextOptions options {
    .inline_content = [](ref<str> id) -> Option<InlineTextContent> {
        if (id != "issue"_str)
            return None();
        return Some(InlineTextContent {
            .placeholder = { .width = 4, .height = 1.5, .baseline = Some(1.1),
                             .unit = TextInlineUnit::Em },
            .children = [](UiTextValue label) {
                return cx::text(label.text()).modifier(cx::Modifier {}.width(cx::Fill));
            },
        });
    },
};
return cx::rich_text(document, options).modifier(cx::Modifier {}.width(cx::Fill));
```

Each occurrence gets its own composition scope and receives its decoded
label. The child can return a button, an icon or a group of elements.
See `examples/gallery/rich_text.cppm` for a button that updates the
surrounding view.

## Placement and lifetime

Use positive logical dimensions or choose `TextInlineUnit::Em` to size the
placeholder relative to the span's font. The optional baseline measures
the distance from its top to the text baseline and defaults to its height.
The paragraph wraps around the reserved box. The child receives that
space as a constraint and is clipped to the box. Changing the child alone
does not change the reserved size.

A repeated ID selects the same kind of content in different positions.
Reflow preserves each mounted child. Unmatching a span or replacing the
document ends that occurrence's composition. Capture owned values in
deferred content. The ID passed to the resolver is borrowed.

The label supplies the selection text and the slot's accessibility label.
Unresolved IDs, invalid dimensions and spans with nested markup keep their
original HTML rendering. Use standard inline spans for placeholders.

Children follow the positions returned by the text service. The current
vectext backend does not support right-to-left shaping. Right alignment
alone does not reorder the text or its children.
