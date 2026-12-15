# Contributing to Brisa Notepad

Thank you for your interest! Brisa Notepad is one of the core applications of [BrisaOS](https://github.com/brisaos/brisaos) and follows its [contributing guide](https://github.com/brisaos/brisaos/blob/main/CONTRIBUTING.md), including the C++17 rules: no exceptions, no RTTI, no C++ standard library, and `ui::Vec` / `ui::String` from `libui.a` instead.

## Workflow

1. Set up a build as described in [`README.md`](README.md).
2. Create a short-lived branch from `main` named `<type>/<short-topic>`, for example `fix/crash-on-resize`.
3. Make the smallest change that solves the problem, and add or update tests in `tests/`.
4. Run the checks inside `text-editor`:

   ```bash
   make check all unit-test
   ```

5. Open a pull request with a [Conventional Commit](https://www.conventionalcommits.org/) title, for example `fix(text-editor): ...`. CI must pass.

Changes to the toolkit, the compositor or the desktop shell belong in [`brisaos/brisaos`](https://github.com/brisaos/brisaos). So does the QEMU integration test for this app, `scripts/test-editor.sh`.

Code, comments, commits and documentation are in English. Do not add dependencies without discussing them first, and do not submit Microsoft/Windows fonts, icons or other proprietary assets.

## Community and security

Please follow the BrisaOS [Code of Conduct](https://github.com/brisaos/brisaos/blob/main/CODE_OF_CONDUCT.md). Report vulnerabilities privately, as described in [`SECURITY.md`](SECURITY.md).
