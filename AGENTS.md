# Project Rules

- Do not use Unicode `U+2014` em-dash characters or their HTML named entity anywhere in source code, comments, benchmarks, or documentation.
- Avoid dramatic historical hooks, legacy-cost cliches, instructional conditional openers, parenthetical taxonomy headers, and rigid two-sentence paragraph templates.
- Mix short declarative sentences with longer technical explanations.
- Keep C99 native extension code strictly compliant with `-std=c99 -Wall -Wextra -Wpedantic -Werror -Wshadow` and formatted via `.clang-format`.
- Keep all GML scripts compatible with GameMaker 2024.x+ structs, arrays, and buffers, and keep wire constants in parity with `native/include/omnibuf_gm.h`.
- Run `just fmt` and `just ci` before finalizing changes.
