# Visual Report — Modern GUI, Typography, and Internationalization (i18n)

## 1. Visual Identity (`X99FPSOPT.cpp`)
Inspired by a clean technology aesthetic: white background, crimson accent, and dark typography:
- **Main canvas**: `#F8FAFC` (alabaster white) with a 5 px crimson top bar (`#C8102E`).
- **Content cards**: `#FFFFFF` with a subtle `#E2E8F0` border and a crimson side bar on the hardware card.
- **Owner-drawn buttons (`BS_OWNERDRAW` / `WM_DRAWITEM`)**:
  - Primary (`ATIVAR / F1`): crimson `#C8102E` with white text; changes to green `#15803D` when active (`RESTAURAR / F2`).
  - Secondary (`TREINAR`, `SALVAR BIN`): `#FFFFFF` background, `#CBD5E1` border, `#0F172A` text.
- **Progress bar**: light `#E2E8F0` track, `#C8102E` fill (`#16A34A` when complete, `#B91C1C` on error), and dynamic contrast for the centered label.
- **Language badge**: discreetly displays `PT-BR`, `EN-US`, `ES-ES`, or `ZH-CN` in the upper-right corner.

## 2. Selected Technical Typography
- **Latin-script languages (`pt-BR`, `en-US`, `es-ES`)**: **`Bahnschrift`** (a geometric font inspired by DIN, preinstalled on Windows 10/11, with high technical legibility and no external dependencies).
- **Simplified Chinese (`zh-CN`)**: **`Microsoft YaHei UI`**, selected automatically through `preferredFontFace(lang)` for crisp CJK glyph rendering without missing characters.

## 3. Automatic Internationalization System (`next/core/shadercpu_i18n.hpp`)
- Automatically detects the Windows interface language at startup through `GetUserDefaultUILanguage()`.
- Supported languages:
  1. Brazilian Portuguese (`pt-BR`, `0x0416`)
  2. English (`en-US`, `0x0409` — default for any unsupported language)
  3. Spanish (`es-ES`, `0x040A` / `0x0C0A`)
  4. Simplified Chinese (`zh-CN`, `0x0804`)
- All strings (title, subtitle, buttons, checkboxes, combo box, progress, banners, status, Admin tips, CPU labels, OSD, and logs) are centralized in `shadercpu::i18n::Strings`, separate from functional logic, with no mixed languages on the same screen.
