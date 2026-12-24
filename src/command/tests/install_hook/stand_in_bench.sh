#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Stand-in for the `blasius` command in bench.install_hook: records its arguments in
# <prefix>/hook-ran.txt, beside the bin/ it is installed in.
printf '%s\n' "$@" > "$(dirname "$0")/../hook-ran.txt"
