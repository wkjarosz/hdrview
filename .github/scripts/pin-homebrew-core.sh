#!/usr/bin/env bash
#
# Pins Homebrew's formulae on an Intel macOS runner. Run it before any `brew install`.
#
# Homebrew stopped building bottles (prebuilt packages) for Intel in September 2026, so the current formulae
# compile from source, which takes about an hour, and its python@3.15 then fails to link because the runner has
# its own. We check out homebrew-core at a revision where every formula the workflows install, and every
# dependency of one, still has an Intel bottle. A formula added to an Intel job needs one there too.

set -euo pipefail

revision=c36952de43157c2c4a4ea05f385031aa29f30354 # 2026-08-28

tap="$(brew --repository)/Library/Taps/homebrew/homebrew-core"
mkdir -p "$tap"
git -C "$tap" init --quiet
git -C "$tap" fetch --quiet --depth 1 https://github.com/Homebrew/homebrew-core.git "$revision"
git -C "$tap" checkout --quiet --force --detach FETCH_HEAD

# without these, brew reads the current formulae from its API and updates the tap
{
  echo "HOMEBREW_NO_INSTALL_FROM_API=1"
  echo "HOMEBREW_NO_AUTO_UPDATE=1"
} >>"$GITHUB_ENV"
