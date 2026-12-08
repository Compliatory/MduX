# `noto-sans` fallback face

`NotoSans-Regular.ttf` is Noto Sans Regular from Debian/Ubuntu `fonts-noto-core` 20201225, redistributed
**unmodified** (sha256 `89c3c497f618fdaa0b2d1e98fef93582f28c71debd2c4a8cdf41f190ced2909d`). It is the fallback face
of [`recipes/font/dejavu-ui.toml`](../dejavu-ui.toml) (#454, ADR-042): `mdux-textbake` rasterises from it only the
glyphs DejaVu Sans does not draw. Nothing links it, and no build step rewrites it.

| | |
|---|---|
| Upstream | https://github.com/notofonts/noto-fonts |
| License | SIL Open Font License 1.1, [`LICENSE-OFL.txt`](LICENSE-OFL.txt) |
| License source | `LICENSE` of the upstream repository, byte for byte; the package's `copyright` file records OFL-1.1 too |
| SOUP entry | [`docs/governance/soup-register.toml`](../../../docs/governance/soup-register.toml) |
