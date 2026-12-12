// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — mdux.tools.joining
// Role: Joining_Type of a code point and the positional form of each letter of a string, for the text baker only.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-028 Script support, shaping in the baker (D2: Arabic joining from ArabicShaping.txt)
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
// LLM: Read ADR-088 first. The form of a letter is a function of the string alone: a transparent character (a mark) is
//      skipped when looking for a neighbour, and a character joins only to one that joins back. The table is generated
//      from the committed ArabicShaping.txt, pinned by digest; a neighbour this module cannot class is Non_Joining,
//      which breaks a join rather than inventing one.

module;

export module mdux.tools.joining;

import std;

export namespace mdux::tools::joining {

/// The Joining_Type values of Unicode chapter 9 (`ArabicShaping.txt`).
enum class Type : std::uint8_t {
    NonJoining,   ///< U
    Left,         ///< L: joins the character after it
    Right,        ///< R: joins the character before it
    Dual,         ///< D: joins both
    JoinCausing,  ///< C: joins both sides and is not drawn as a letter (U+200D, the tatweel)
    Transparent,  ///< T: skipped in finding a neighbour (a mark)
};

/// The form a letter takes, which selects the `isol`, `init`, `medi` or `fina` feature of the font.
enum class Form : std::uint8_t {
    None,      ///< not a joining letter: a non-joining character, or a transparent one
    Isolated,  ///< a joining letter with no neighbour it joins
    Initial,   ///< joins the letter after it
    Medial,    ///< joins both
    Final,     ///< joins the letter before it
};

/// The Joining_Type of `point`. A code point the data does not list and that is not Mn, Me or Cf is `NonJoining`.
[[nodiscard]] Type typeOf(char32_t point) noexcept;

/// The SHA-256 of the `ArabicShaping.txt` the table was generated from, lower-case hexadecimal.
[[nodiscard]] std::string_view dataDigest() noexcept;

/**
 * @brief The positional form of every character of `text`, in logical order.
 *
 * A character joins the one before it when it is Right, Dual or Join_Causing and the nearest non-transparent character
 * before it is Left, Dual or Join_Causing; the next one likewise the other way. Both, one, or none give `Medial`,
 * `Final` or `Initial`, or `Isolated`. Whatever lies between two letters and is transparent does not separate them.
 */
[[nodiscard]] std::vector<Form> formsOf(std::span<const char32_t> text);

}  // namespace mdux::tools::joining
