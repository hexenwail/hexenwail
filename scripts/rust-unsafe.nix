# SPDX-License-Identifier: GPL-2.0-or-later
let pkgs = import (builtins.getFlake (toString ../.)).inputs.nixpkgs {};
in pkgs.python3.withPackages (ps: [ps.tree-sitter ps.tree-sitter-rust])
