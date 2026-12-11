# ADR-076: Bounded quantity entry

## Status
Proposed

## Context
Epic #388 child E5 (#541, drafted as A2-DRAFT-E5) adds entry of a dose, rate or volume. `NumericDisplay` only shows a
number, and the range controls of ADR-038 step through a grid: neither lets an operator type a value. Typing is where a
quantity goes wrong. Questions needing a decision: how the value is represented, what is refused and when, what a
read-back requires, what ends an entry, and how it is verified.

## Medical Device Considerations
- IEC 62366: the failure modes considered are below. The wording, the read-back layout, the timing and whether a typed
  keypad suits a given quantity need usability and clinical review. None has been made here.
- IEC 62304: entry, refusals, interruptions and no-allocation are covered by `tests/medui/`, the rendered states by
  `verify.screen.quantity-panel` and `verify.screen.gallery-quantities`, and replayed entries by the
  `quantity-panel-entry` and `quantity-panel-limits` scenarios.
- Risk management: records in `software_development_file/records/bounded-quantity-entry.json`.
- Cybersecurity: no change.
- Limits are a manufacturer's. The committed screens use demonstration figures. Nothing here establishes
  certification or compliance.

| Failure mode | Control |
|---|---|
| Decimal slip (`.5` read as `5`, `05` for `0.5`, `5.` left unfinished) | A naked separator, a second one, a digit after a leading zero and a separator with nothing after it are refused. The read-back writes the value without leading zeros, with its unit, in the locale's format. |
| A digit too many | Whole digits beyond `hard_max`'s, and fraction digits beyond the template's, are refused as typed. Nothing is rounded or truncated. |
| Unit misread or confused | One declared unit per input, which the template must write; the unit is drawn with the value in the entry and the read-back. |
| Soft limit crossed without notice | The read-back says which limit in words and with a mark, so colour is not the carrier (ADR-034). |
| Read-back skipped | `confirm: ReadBack` is required. A keypad commit only asks for the read-back; the confirmation is a separate action, at least 300 ms later. |
| Confirmed by bounce, by a stale entry or by a later operator | The gap, the cancellations and the idle timeout of decision 6. |
| Value in force changed under the entry | The entry is cancelled. |

## Decision
1. **Local extension** (ADR-027 D3): `QuantityInput` declares `width`, `height`, `source`, `requirement`, `template`,
   `unit`, `hard_min`, `hard_max` and `confirm`, and optionally `soft_min` and `soft_max`. `quantity_confirm` has one
   member, `ReadBack`. There is no `color` field: the face is the keys' neutral fill, so a product cannot make two
   inputs differ by colour alone.
2. **Fixed point.** The four limits share one fraction-digit count, and the template is `#+(.#+)? SYMBOL` with at most
   nine digits, that fraction count and the declared unit's symbol (`MDUX-X048` otherwise, an unknown unit included).
   `hard_min < hard_max`, soft limits within them and `soft_min <= soft_max` (`MDUX-X007`, the contract's
   range-inconsistent). Negative values are refused. The runtime module holds no floating-point type or conversion,
   which a test checks on its source.
3. **One keypad.** Exactly one `NumericKeypad` targets each input: `DigitsDecimal` where the template has a fraction,
   `Digits` where it has none (`MDUX-X049`). That keypad is not inside a page, drawer or dialog (`MDUX-X049`),
   which could take it off the display while the input stays.
4. **Refuse, never clamp.** A character that cannot be part of the number marks the entry refused. A locale digit or
   decimal separator in a place the number cannot have it is shown where it was typed. Any other character (a sign, a
   letter, another locale's separator, a separator where the template has no fraction, or one past the entry's
   capacity) is not stored or shown, as `FieldEditor` leaves a refused scalar unstored (ADR-053, ADR-054): the entry
   has no font to check it against, and a glyph outside the baked subset would refuse the whole frame. What was typed
   before it stays, with the refusal's word and mark. A refused entry takes nothing more, and delete empties it. A value outside the hard range is refused when the
   read-back is asked for, and the host is given nothing.
5. **Read-back, then confirm.** The keypad's commit key (or `Enter`) shows value and unit with a cancel and a confirm
   answer. Only a confirm yields a `QuantityCommit`, which names the node, `source`, `requirement`, unit, fixed-point
   value and soft breach. A confirm press sooner than `minQuantityConfirmGapMs` (300 ms, provisional) after the
   read-back appeared starts nothing and restarts the gap. A press must go down and up on the same answer.
6. **An entry starts only on an input on display**: its package is the shown screen and no modal layer is open.
   **Every doubt cancels** and leaves `source` untouched: cancel, `Back`, a cancelled pointer, a dropped batch, focus moved
   to another control or lost by a keyboard entry, the input declared otherwise (limits, unit, source), a press that lands on none of the input's value, its answers and its keypad's keys, another screen, locale or number format, a modal layer, a
   running transition, a disabled control, injected time going backwards, `quantityIdleTimeoutMs` (60 s, provisional)
   without input, and the bound value changing. A new entry starts empty, never from the value in force.
   A pointer entry holds no keyboard focus, and a press takes the focus to no control, so an empty focus ends only an
   entry the keyboard held and the pointer has not since taken over, as `ConfirmGate` does (ADR-075). A host that loses
   its input (window focus, power, a new storage) calls `cancel()`. Every call after the entry starts takes the
   input's package and compares the declaration, and a release for another package cancels, so a press still down is
   held to what the entry is.
7. **Words.** Seven package keys (`STR-QUANTITY-READBACK`, `-BELOW-SOFT`, `-ABOVE-SOFT`, `-OUT-OF-RANGE`,
   `-INVALID`, `-CANCEL`, `-CONFIRM`), required in every approved locale and pairwise different as drawn
   (`MDUX-X050`). A soft warning adds a solid square, a refusal an outlined one; the answers differ by outline weight.
8. **Placement.** It is not placed on a page, step, drawer or dialog (`MDUX-X039`), nor on a product's frame screen or
   a modal layer (`MDUX-X051`): an entry would otherwise have to survive being hidden, or cover the frame. Nothing may
   cover it. Right-to-left arrangement moves it and keeps digit order.
9. **Keyboard.** The input is one focus stop. Digits come from the host's keyboard or the keypad; `Enter` asks for the
   read-back and a second, later `Enter` confirms.
10. **Verification.** `mdux-verify-ui` renders entry, each refusal and each read-back, soft-limit states included, in
    every locale, and checks words and distinctness. The vertex cost is fixed (`mdux.medui.cost`).

## Alternatives Considered
- **Floating point, formatted for display.** Rejected: the value applied could differ from the one read.
- **Clamping to the nearest limit.** Rejected: it applies a value nobody typed.
- **Pre-filling the entry with the value in force.** Rejected: editing it is how a stray digit survives unnoticed.
- **The keypad's commit key confirming the read-back.** Rejected: two taps on one key would skip the read-back.
- **Hosting it in a dialog.** Rejected for now: the entry's lifetime would be tied to a layer's.

## Consequences
- Positive: through `QuantityEntry`, no value reaches a host without having been typed in range, shown with its unit
  and confirmed.
- Negative: a host must hand over its input, time, focus loss and the values in force. Applying the commit, auditing it
  and checking limits again in the device that acts on it remain the host's.
- A keypad key is not debounced: a bounced digit appears in the entry, and the read-back is the only control.
- Digits cannot be entered with a rotary encoder alone, since on-screen keys are pointer-only (ADR-060).
- The 300 ms gap and 60 s timeout are provisional and unvalidated.

## References
- [A2-DRAFT-E5](../parity/dictionary-extension/A2-DRAFT-E-clinical.md)
- ADR-018, ADR-027, ADR-034, ADR-038, ADR-051, ADR-053, ADR-054, ADR-058, ADR-060, ADR-064, ADR-075
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
