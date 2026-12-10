# ADR-061: Dialogs with a closed set of answers

- **Status:** Accepted (2026-12-10, by maintainer instruction)
- **Date:** 2026-12-10
- **Issue:** #533 (epic #388, child D2)
- **Builds on:** [ADR-059](ADR-059-screens-layers-and-navigation.md) decisions 5 and 6, [ADR-060](ADR-060-focus-order-and-non-pointer-activation.md)

## Context

A dialog asks the operator a question and takes input until it is answered. ADR-059 supplies the mechanism, a
screen drawn over another, so what remains is what a dialog is made of, what it answers with, and what it may
cover. The hazards are a dialog that hides an alarm or the patient identity, a press that reaches the control
beneath, and a reading behind the dialog that is taken to be frozen.

## Decision

1. **Two components.** `Dialog` is a container: its children are a Column between its title and its answers,
   and it requires a `requirement`. `MessageBox` is a leaf with a `title` and a `text` and an optional
   requirement. Both state `buttons` and `source`, and have no colour field: title, text and answers are drawn
   in `Theme.Colors.Title`.
2. **The answers are a closed set.** `Ok`, `OkCancel`, `YesNo`, `ConfirmCancel`, affirmative answer first. The
   words are the fixed keys `STR-DIALOG-OK`, `-CANCEL`, `-YES`, `-NO` and `-CONFIRM`, required in every
   approved locale, and the two answers of one dialog must draw distinct words. A press yields the member's name
   as `PressAction::answer` beside `source`; no callable is stored.
3. **A dialog is a layer, and an answer closes it.** One dialog a screen (`MDUX-X032`), and in a product only on
   a layer screen (`MDUX-X033`). The product compile adds a `Back` edge for the dialog, with the transition of
   the control that opened the layer and the dialog's requirement, or the opener's where it has none. The
   navigator is unchanged.
4. **Modality is ADR-059's.** Beneath the layer only a `CriticalButton` resolves. The reserved-region rule is
   the one never-cover table, `layerMayCover()`, reported as `MDUX-X025`; this is the draft's
   modal-occludes-reserved-region diagnostic, and no second table or code exists. The alarm band (#388 child E1)
   and the patient banner (E11) are to be added to that table when they exist.
5. **Keyboard and focus.** `Cancel` or `Back`, pressed and not repeated, gives the `Cancel` answer where the set
   has one; `Ok` and `YesNo` give none, so a question is not answered by dismissing it. A pointer press armed on
   an answer is voided by a pointer cancel or a focus leave, which is "cancel on focus loss": the press is
   cancelled, the dialog is not answered. Nothing answers while the layer's transition runs.
6. **No dimming.** The surface outside the layer's extent is drawn unchanged and updated. Dimming it would
   lower the contrast the screen beneath was compiled against (ADR-033) and could make a live reading look
   stale. The layer is marked by its opaque ground and border.

## Consequences

A dialog cannot be a base screen, two dialogs cannot stack, and a dialog whose question needs a third answer is
authored as ordinary buttons in a layer. Nothing here has had a usability evaluation, and no native reader has
reviewed the answer words of the gallery's text packages.
