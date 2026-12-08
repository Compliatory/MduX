# ADR-048: Machine-readable marks from build-time encoding

## Status
**Proposed** (maintainer acceptance). Epic #388 child C6, issue #493.

## Context

A device identifier, a pairing code or a link to instructions for use can only reach a screen as a
hand-baked `Image`, with nothing checking that it encodes what it claims to. A2-DRAFT-C6 proposes
`QrCode` and `Barcode` with static payloads. A mark is useless unless a scanner reads it, and harmful
if it reads as something else.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** `HAZ-MRK-001`: a mark
  encodes something other than the authored payload, and pairs the wrong device or identifies the
  wrong unit. Decisions 1, 6 and 7 control it; the residual is that the authored payload itself may be
  wrong, which only the GS1 check digits catch, and only in part. `HAZ-MRK-002`: a mark that does not
  scan, leaving an operator without the identity or the instructions; decisions 4 and 5 refuse the
  layouts and colours this repository knows to defeat a scanner; module size on a physical panel, glare
  and a damaged display stay open. `HAZ-MRK-003`: a static mark read as describing live state, such as
  another patient's or an earlier lot's: the payload is fixed in the compiled screen, and nothing marks
  it as such to the operator.
- **`IEC 62304:2006 §5.3 Software architectural design`.** Encoder and decoder are host tools. The
  governed runtime gains a loop over rectangles, no encoder and no new draw mode.
- **`IEC 62304:2006 §8.1.2 Identify SOUP`.** No third-party encoder or decoder is added.
- This ADR establishes no certification, UDI-compliance or symbology-conformance claim.

## Decision

1. **The compiler is the baker.** `mdux-meduic` encodes the payload and writes the dark modules into
   the screen package, which is committed and byte-compared (ADR-007). There is no separate asset kind:
   the payload is authored in the screen, so a second recipe would only repeat it. As for an `Icon`
   (ADR-036), the device reads nothing and cannot check the grid against the payload.
2. **The encoder is written in this repository** (`mdux.tools.mark`), in preference to registering a
   library as SOUP. It is deliberately small: QR byte mode, versions 1 to 10, printable ASCII; Code 128
   code sets B and C; at most 48 data characters.
3. **GS1-128** payloads are written `(AI)data(AI)data`. FNC1 follows every element whose length the
   GS1 predefined-length table does not fix. Predefined lengths and the SSCC, GTIN and GLN check digits
   are verified; whether an identifier exists, date validity and the meaning of any data are not.
4. **Whole pixels, quiet zone inside the node.** A module is the largest whole number of device pixels
   that keeps the grid and its quiet zone (four modules around a QR symbol, ten left and right of a
   barcode) in the node; the grid is centred and a barcode's bars take the node's height. A payload the
   symbology cannot carry, or a grid that does not fit at one pixel a module, is `MDUX-X014`. A budget
   too small for the marks together with the screen's other fixed content (panels, dividers, images,
   icons, static words) and its tables and charts is `MDUX-X013`. The cost of controls and live
   readings beside a mark is not counted by the compiler; `mdux-verify-ui` renders the whole screen
   under the declared budget and fails there.
5. **Dark on light in every theme.** A mark is opaque black on opaque white, over the whole node,
   whatever the theme and whatever lies beneath: many readers do not read light on dark. A mark
   therefore takes no colour token, no `ColorHash` check and no interaction or data-quality state, and
   an open `Dropdown` may not cover it (`MDUX-X010`).
6. **The frame is read back.** `mdux-verify-ui` decodes each mark from the rendered pixels of its node,
   in every scope and theme, and refuses (`VUI016`) a pixel that is neither ink nor paper, a symbol that
   does not read, another payload, correction level or symbology. The decoder is given the pixels only;
   it corrects no errors, so a single wrong module fails.
7. **What the round trip does not show.** Encoder and decoder were written together and share their
   tables and their reading of the specifications; a mistake in both passes. The independent evidence is
   the published figures the tests hold the codec to (error-correction codewords of two worked examples,
   format information strings, byte capacities of versions 1 to 10, the module count and bar parity of
   every Code 128 pattern, one check symbol). **No third-party reader or physical scanner has read a
   committed frame.** That is required before these components are relied on, and is left to the
   maintainer.

`QrCode`, `Barcode` and `MDUX-X014` are local extensions (ADR-027).

## Alternatives considered

- **A separate mark asset kind with a baker of its own**, referenced from the screen by id. It adds a recipe, a package and a
  digest to approve for data the screen already determines.
- **Registering an encoder as SOUP.** A maintained library has more field evidence than this code. It
  was not taken because the need is a small, bounded subset; the cost is decision 7.
- **A bounded on-device encoder** for dynamic payloads. A separate decision; not proposed.
- **Themed marks** with a declared contrast minimum. Contrast does not express polarity.

## Consequences

- A screen's package grows with each mark; a version 10 symbol records on the order of a thousand runs.
- Changing a payload is a screen change, re-baked and reviewed.
- No human-readable interpretation is drawn under a barcode; an author places a `Label`, and nothing
  checks that it says what the bars say.
- Alphanumeric and numeric QR modes are absent, so a symbol can be one version larger than necessary.

## Not covered

Dynamic payloads, other symbologies (including DataMatrix), minimum physical module size (G3 and G4
state no figure for marks), and mirroring (F5).
