# Markdown reference

The renderer implements a documentation-focused subset of Markdown. Everything
else is shown as escaped text.

## Inline

Use *emphasis*, **strong text**, ~~strikethrough~~, `inline code` (including
multi-backtick spans like `` `code` ``), and [links](https://example.com).
Escape a marker with a backslash: \*not emphasis\*.

## Blocks

- bullet lists
  - with one level of nested items
- and wrapped multi-line
  continuations

1. numbered lists
2. keep their order

| Feature | Status |
|---|---|
| GFM pipe tables | Supported (with alignment and `\|` escapes) |
| Heading anchors | GitHub-compatible `id` slugs |

```joyeer
// fenced code with optional language badge
let greeting = "<b>escaped</b>"
```

---

Raw HTML such as <script>alert(1)</script> is escaped, not executed.

## Not supported

Deeply nested lists beyond two levels, images, reference links, and raw HTML.
