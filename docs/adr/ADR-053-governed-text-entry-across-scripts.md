# ADR-053: Governed text entry across scripts

## Status
**Proposed** (maintainer acceptance). Epic #388 child F11, issue #497. Implements the Tier 1 normalisation row of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D2 and extends [ADR-018](ADR-018-bounded-input-and-update-order.md).

## Context

The maintainer decided on 8 December 2026, settling open decision 4 of epic #388, that **governed text entry is
offered for joining and stacking scripts**. This ADR says how, per script tier of ADR-028, inside a device boundary
that does not move: no shaping, no font-table walk and no reflow on the device (ADR-010, ADR-028).

`TextInput` draws its value on a fixed-pitch grid (`mdux.medui.field`, ADR-010 decision 4 as amended by #260): one
scalar per cell, one glyph per scalar. Input arrives as `TextEvent` scalars the platform already resolved. Nothing
said what a combining mark does, or which normalisation form a bound value is in.

## Decision

### 1. One form: NFC, with no combining mark, composed in governed code

A bound value is in NFC and holds no combining mark. `mdux.medui.compose` brings what is typed to that form, over
tables generated from the committed Unicode 16.0.0 data (`tools/text/generate_composition.py`):

- A letter of Latin, Greek or Cyrillic that NFC would replace (U+212B, U+2126, U+1F71) is held as NFC writes it.
  Any other scalar that NFC replaces, splits or joins to what precedes it - U+0958, a CJK compatibility ideograph, a
  lone Hangul vowel jamo - is refused (`NotNormalised`), in every script, until the child that offers that script says
  how it is composed.
- A combining mark composes with **the letter the edit just before it entered**, and with no other. A caret move, a
  deletion, a focus change, a key, or a refused edit closes that letter, and a host that dropped input closes it
  with `FieldEditor::interrupt()`. A mark with no open letter is refused
  (`MarkWithoutBase`), never attached to whatever happens to stand left of the caret.
- The letter and its marks are decomposed, put in canonical order and recomposed, so `e`, circumflex, dot below and
  `e`, dot below, circumflex both give `ệ`.
- A pair that does not make one scalar is refused (`NoPrecomposedForm`): a cell holds one scalar and the device
  positions no mark.
- The node's and the font's charsets judge the composed letter. A mark adds no cell, so a full field accepts it.
- A value the host binds (`FieldEditor::create`, `TextInputBinding::create`) that holds a mark or a replaceable
  scalar is refused, not rewritten.

Composition is on the device rather than on the host so that one rule holds for every host, keymap and on-screen
keyboard. The cost is one bounded table lookup per keystroke and no allocation. A limit, stated: each mark must
compose when it arrives. A letter whose precomposed form is reachable only after a second mark, with no form for
the first, is refused at the first; no Vietnamese or Russian letter is one. A mark of any script (general category
M) is refused from a value, whatever a field's charset says; only the combining diacriticals compose. Tier 4's
spelled-out entry holds its signs in the value, so the child that builds it amends this rule for those scripts.

### 2. Per tier

| Tier | Scripts | Governed entry | State |
|---|---|---|---|
| 1 | Latin, Greek, Cyrillic | the fixed-pitch grid, decision 1 | **implemented**; exercised in Vietnamese and Russian |
| 2 | Hebrew | the grid, cell 0 at the right | designed; waits for F5 and an approved locale |
| 2 | Arabic, Persian | the grid, cell 0 at the right, **each letter in its isolated form** | designed; waits for F5, F6 and an approved locale |
| 3 | Hangul | the grid, one syllable per cell, composed from jamo by Unicode's arithmetic rule | designed |
| 3 | Han, Kana | a host input method delivers committed scalars; a governed candidate list shows its candidates | designed |
| 4 | Devanagari and other Indic, Thai | the grid, **spelled out**: one cell per scalar, in the order typed | designed; waits for F8 and an approved locale |

**Tier 2.** A field has one declared direction, compiled with the screen (F5). Cell *k* of a right-to-left field is
the *k*-th from the right, a placement as certifiable as today's. The caret moves **logically**: `CaretRight` is
forward in the value, and the host maps its arrow keys to the field's direction, so that the key pointing left moves
the caret left. A right-to-left field admits right-to-left letters and the space only. Digits or Latin letters in it
would need the bidirectional algorithm on the device to be shown in their order, which the boundary excludes: an
identifier made of digits is a separate left-to-right field. Hebrew points have no precomposed form and are refused.

Arabic letters change shape with their neighbours. Choosing that shape on the device is shaping. Inside the boundary
the entered value is therefore shown letter by letter, each isolated and unjoined, and a lam followed by an alef as
two letters. **The joined presentation of a value being entered cannot be built inside the boundary.** Building it
would need ADR-010 and ADR-028 amended to admit a baked joining table that selects one of four measured forms from a
letter's two neighbours. This ADR does not take that step and does not narrow the maintainer's decision: entry is
offered, in the unjoined form, subject to a native reader finding it readable. If one does not, the amendment above
is the question to put to the maintainer.

**Tier 3.** A Hangul syllable is composed from its jamo by an arithmetic rule with no table and no font read, at the
same point as decision 1's marks. Han and Kana are not typed character by character: the input method stays on the
host, outside the governed zone, and delivers each committed scalar as a `TextEvent`. Its candidates are shown by a
governed list, bounded and paged as `OptionList` is (ADR-043), over scalars the field's font holds. ADR-018's
deferral of composition strings stands: the device receives committed text only. A field's font must hold every
scalar it may show, so the atlas a Han field needs is a budget decision of the locale's approval.

**Tier 4.** Devanagari reorders and stacks, Thai stacks. Inside the boundary each scalar takes its own cell in the
order typed, a combining sign drawn on a dotted-circle carrier baked as one glyph, a virama visible. That needs the
carrier glyphs in the restricted charset, which ADR-039 keeps marks out of today, and its amendment belongs to the
child that adds them. **The clustered presentation of a value being entered cannot be built inside the boundary**;
it would need an on-device shaper, which ADR-010 and ADR-028 exclude. The same condition applies: native-reader
acceptance of the spelled-out form, or a question back to the maintainer.

### 3. Selection within a value

Not offered. The editor has a caret and no range. Selection is decided with B5 (#488), which adds the components that
would use it.

### 4. On-screen keyboard layouts are a baked asset

The kind B5 consumes is defined here. B5 writes the baker and the screen-compiler check, and says so where it has to
depart from this.

- Source `recipes/keyboard/<id>.toml`: `[package]` with `id` and `locale`; `[keys]` with `rowLengths`, and three
  positional arrays over the keys in reading order: `commands` (`Scalar`, `Shift`, `DeleteBack`, `Commit`),
  `scalars` and `shifted` (a code point, or 0 for none and for a command key). At most 8 rows of 16 keys.
- Artifact `generated/keyboard/<id>/package.json`, canonical JSON with a `report.json` (ADR-007): `schemaVersion`,
  `id`, `locale`, and `rows`, each an array of `{command, scalar, shifted}`.
- A key's scalar is either what NFC writes for a letter, digit or sign, or a combining mark handled by decision 1.
- **Static check, in the screen compiler, per approved locale:** every letter, digit and sign the layout can produce
  is inside the target field's `charset`; every mark key composes with at least one of those letters into a scalar
  inside it. A layout that fails is a build error, and so is an approved locale with no layout.
- Every key is a press target held to the touch minima (ADR-049) and every key legend to the legibility minima
  (ADR-050).

## Consequences

- `mdux.medui.compose` is a new governed module. `FieldEditor` gains `MarkWithoutBase`, `NoPrecomposedForm` and
  `NotNormalised`; `TextInputBinding` refuses with `TextInputNotNormalised`.
- A field that is to take Vietnamese or Russian needs a font whose restricted charset holds those letters. Cells are
  as wide as the widest of them, so `entry-panel` has its own package, `dejavu-entry`.
- A host must tell the operator that a keystroke was refused. MduX returns the refusal and draws nothing for it.
- Hazards are in the risk file as `HAZ-ENTRY-001` to `HAZ-ENTRY-005`.
- No right-to-left, Han, Hangul, Indic or Thai entry is implemented, and no locale is approved by this ADR.

## Alternatives considered

- **Composition on the host, marks refused on the device.** No table on the device, but each host and keyboard would
  carry the rule, and a dead-key sequence a host did not compose would be refused.
- **Keeping decomposed sequences in the value.** Needs mark positioning on the device, excluded by ADR-010.
- **No governed entry for joining and stacking scripts.** Rejected by the maintainer's decision.
