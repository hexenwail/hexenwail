# hexenwail — full asset suite

The artwork derives from the flask x15 icon master, the portal and
serpent gallery backdrops, and the gold blackletter wordmark
(UnifrakturMaguntia; the I is drawn as two stacked Pirata One Is — the
font's own capital I reads as a G). Banners and wallpapers carry the
suite's 90s retro grade (block pixelate, 128-colour Floyd–Steinberg
dither, saturation ×1.16, contrast ×1.05). Icons are clean — the dither
grade turns to noise at 16px.

To package the checked-in icons for desktop and web, run
`bash tools/gen_icons.sh` from the repository root. Verify the packaged
files with `python3 tools/test_icons.py`.

The PNGs here are finished artwork. The original design sources, fonts
and `build-suite.py` are not included, so this checkout cannot regenerate
the banners or wallpapers.

## icons/

| File | Use |
|---|---|
| `icon-16/24/32/48/64/128/180/192/256/512/1024.png` | App / desktop / web icon sizes |
| `icon-maskable-512.png` | Android adaptive icon (art at 80%, safe-zone padded) |
| `apple-touch-icon.png` | iOS home screen (180×180) |
| `favicon-16.png`, `favicon-32.png` | Browser favicons |
| `favicon.ico` | Windows/browser multi-size icon (16/24/32/48/64) |
| `hexenwail.icns` | macOS icon bundle |

## desktop/

| File | Use |
|---|---|
| `wallpaper-portal-1920x1080.png` | 1080p wallpaper, portal backdrop |
| `wallpaper-portal-2560x1440.png` | 1440p |
| `wallpaper-portal-3840x2160.png` | 4K |
| `wallpaper-portal-3440x1440.png` | Ultrawide |
| `wallpaper-portal-phone-1080x1920.png` | Phone (stacked lockup) |
| `wallpaper-serpent-1920x1080.png` | 1080p, serpent backdrop |
| `wallpaper-serpent-3840x2160.png` | 4K, serpent backdrop |

## web/

| File | Use |
|---|---|
| `og-image-1200x630.png` | Open Graph / social share image |
| `github-social-1280x640.png` | GitHub social preview |
| `x-header-1500x500.png` | X/Twitter profile header |
| `facebook-cover-1640x924.png` | Facebook page cover |
| `youtube-banner-2560x1440.png` | YouTube channel banner (lockup in the centre safe area) |
| `discord-banner-960x540.png` | Discord server banner (also itch.io banner size) |
| `twitch-offline-1920x1080.png` | Twitch offline screen |
| `steam-hero-1232x706.png` | Steam hero capsule |
| `steam-header-920x430.png` | Steam header capsule |

`suite-preview.png` is a contact sheet of every PNG in the set.

ModDB-specific artwork is not included in this suite.
