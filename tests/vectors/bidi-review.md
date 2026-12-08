# Review record: the right-to-left clinical corpus (#498, ADR-052)

The corpus is the table of Hebrew and Arabic strings and their expected visual order in
`tests/text/BidiTests.cpp`.

| What was checked | By | Result |
|---|---|---|
| The expected orders against the algorithm and the isolation rule of ADR-052 | the author of #498, 2026-12-08 | agree |
| The expected orders as a reader of Hebrew would read them | nobody | **owed** |
| The expected orders as a reader of Arabic would read them | nobody | **owed** |

No right-to-left locale may be approved while a row above is owed. A review names the reader, the date, the
revision read and each case found wrong.
