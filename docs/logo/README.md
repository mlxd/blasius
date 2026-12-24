# blasius logo files

| File | Use |
|---|---|
| `blasius-logo.svg`, `-dark` | Main logo, for light and dark backgrounds |
| `blasius-stacked.svg`, `-dark` | Symbol above the name, for square spaces |
| `blasius-mark.svg`, `-dark` | Symbol alone, 64 px and up |
| `*-black.svg`, `*-white.svg` | One colour, for print, stickers and engraving |
| `favicon.svg`, `favicon.ico` | Browser icons. The SVG follows light/dark mode |
| `blasius-avatar.svg` | Square avatar, safe in a circular crop |
| `blasius-social-preview.svg` | 1280 x 640 link preview |
| `png/` | PNG copies |

Below 64 px, use the `png/favicon-*` cuts, not the full symbol.

Colours: ink `#22252A`, orange `#C5512D`. On dark: `#ECEDEE`, `#E4703F`.
Lettering: Crimson Text (SIL Open Font License), already converted to outlines.

## In a GitHub README

```html
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/logo/blasius-logo-dark.svg">
  <img src="docs/logo/blasius-logo.svg" alt="blasius" width="420">
</picture>
```
