# ADR-054: Text entry components over baked keyboard layouts

## Status
**Proposed** (maintainer acceptance). Epic #388 child B5, issue #488. Local extension A2-DRAFT-B5
([ADR-027](ADR-027-dictionary-extension-and-local-extensions.md)). Implements the layout asset of
[ADR-053](ADR-053-governed-text-entry-across-scripts.md) decision 4, with the one departure of decision 4 below.

## Context

`TextInput` edits one line from `TextEvent` scalars a host delivers. A device without a physical keyboard needs
the keys on the screen, a note needs more than one line, and a code must be able to be entered without being
shown. All three have to stay inside the fixed-pitch grid of [ADR-010](ADR-010-no-on-device-text-shaping.md)
decision 4: the device positions one scalar per cell and decides no line break.

## Decision

### 1. `TextArea` is the same field over several lines

`TextArea` takes `source`, `max_length`, `max_lines`, `color`, a required `requirement` and an optional
`charset`. It compiles to the payload of `TextInput` with a line count.

- A line holds `ceil(max_length / max_lines)` scalars. At most 8 lines and 256 scalars.
- **Nothing wraps.** A line ends only at U+000A, which the operator types. A device that broke lines could split
  `120` into `12` and `0`.
- `max_length` counts line breaks. A full line, an extra line, a scalar outside the charset, or a deletion that
  would join two lines into one that is too long is refused and changes nothing.
- A committed value that does not fit is refused as a whole by `TextInputBinding::create`.
- The caret is drawn on the line it is in, with the value or not at all.

### 2. `mask` on `TextInput`

`mask` is `Plain` (default) or `Masked`. A masked field draws one solid square per scalar, spaces included, and
holds the scalars. Composition, charsets and `max_length` are unchanged. The number of scalars stays visible.
`TextArea` has no `mask`: nothing asks for a masked note. Masking is a display property, not a protection of the
value, which the host holds in its own storage.

### 3. `Keyboard` and `NumericKeypad` name one target

`Keyboard` takes `layout: kbd("ID")` and `target`; `NumericKeypad` takes `keys` (`Digits`, `DigitsDecimal`,
`DigitsSign`) and `target`. A target that is no `TextInput` or `TextArea` of the screen is `MDUX-X018`.

A press resolves to the keyboard node and a key index. `keyStroke()` turns that into one scalar or one command
**for the target and no other field**; the host applies it with the target's `FieldEditor`. The library edits
nothing by itself. A pointer press on a key focuses the target. On-screen keys are not focus stops: an operator
with a physical keyboard types into the field directly. `Shift` is a lock the host holds and passes back in
`KeyboardView`; `Commit` asks the host to leave editing.

A keypad's keys are laid out by the compiler: `1` to `9`, then `0`, delete and commit. The key beside `0` is the
decimal separator of **each locale's** `[numberFormat]` (ADR-051) for `DigitsDecimal`, and its minus sign for
`DigitsSign`.

### 4. Layouts are baked, and the screen carries the keys

`mdux-kbdbake` bakes `recipes/keyboard/<id>.toml` to `generated/keyboard/<id>/` in the format of ADR-053
decision 4. A screen recipe maps a name to one package per approved locale:

```toml
[keyboards]
names    = ["main", "main"]
packages = ["generated/keyboard/latin-en-us/package.json", "generated/keyboard/latin-fr-fr/package.json"]
```

The compiler copies every approved locale's keys into the compiled screen, as it does icon geometry (ADR-036).
The device reads no layout package and picks the locale of the bound words; a `KeyboardView` naming another is
refused.

**Departure from ADR-053 decision 4:** the commands gain `NewLine`, which a `TextArea` needs. One layout serves
both kinds of field: for a keyboard of a `TextInput` the compiler leaves the `NewLine` keys out of the compiled
screen, the rest of the row sharing its width. What was left out is visible in the artifact and in the verified
frame.

### 5. Static checks, per approved locale

- Every scalar a key types, shifted or not, is one the target admits (its `charset` within the font's). A
  combining mark composes with at least one letter of that keyboard into an admitted scalar. `MDUX-X019`.
- An approved locale with no layout under the name is `MEDUI-E035`.
- Every key legend is drawable by the screen's font inside its face (`MEDUI-E050`).
- Every key of every locale is a touch target (`MDUX-X015`, [ADR-049](ADR-049-touch-target-minima-in-physical-units.md)),
  every legend is held to the legibility minima (`MDUX-X016`,
  [ADR-050](ADR-050-minimum-text-size-at-a-declared-viewing-distance.md)), and the key ink and face to the declared contrast
  (ADR-033).

### 6. Selection within text is deferred

No range of a value can be selected. A selection would change what a keystroke does (replace rather than
insert), so that one wrong key removes several characters at once; it needs a second ink and face held to
contrast in every theme, a way to extend it without a pointer, and a rule for composition across it. No
committed screen or requirement needs it, and a caret with deletion covers correction. A product that needs it
raises an issue with the use that justifies those four.

## Consequences

- `ScreenPackage` gains `KeyboardSpec`, and `TextInputSpec` gains `lines` and `masked`, written only when not
  the default, so existing screens keep their bytes.
- `dejavu-entry` gains the pilcrow and three arrows the command keys show. A field with no `charset` using that
  font would admit them from a host.
- The scenario compiler names a key by position or by `shift`, `delete`, `newline`, `commit`, `space`, since a
  scenario is replayed in every approved locale.
- Hazards are in the risk file as `HAZ-ENTRY-006` to `HAZ-ENTRY-009`.
- **The four committed layouts are demonstrations.** No native reader and no user of those locales' keyboards has
  reviewed them, and no locale is approved by this ADR. The change needs maintainer review.

## Alternatives considered

- **A layout package read on the device.** One more artifact to bind and to refuse at run time, for data the
  compiler has already checked against the target.
- **Wrapping a `TextArea`.** Rejected by ADR-010's reasoning and decision 1.
- **Keys that type into whatever has focus.** The static charset check would then be a check of nothing.

Note (#557): ADR-091: a locale switch blurs the keyboard operator and ends a typed entry.
