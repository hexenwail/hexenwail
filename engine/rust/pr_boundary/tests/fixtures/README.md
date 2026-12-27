# VM host dispositions (#1746)

Run `nix develop .#rust-harness -c bash engine/rust/pr_boundary/tests/gen_fixtures.sh` from the repository root on x86-64 Linux. Append `--check` for an audit. The generator uses the original interpreter and direct callbacks, without the checked driver or the Rust interpreter. Shared production world, message and server helpers remain linked. The release lane alone runs the checked protocol, real entity and listen recovery fixtures and the existing tick checks.

Each case records the process exit code and ordered console streams, including image identity, continuation, stack, arguments, globals and host cleanup. The independent disposition property requires exactly one terminal event, no return after a fault, and restoration of the server image and outer slot before a successful return. The 14 listen cases exit normally; the 12 h2ded and 11 hwsv cases exit 77 on fatal errors and 0 on success.

`tests/mutants.sh` ran the same isolated profile, charge, bad-call, builtin-entry, enter, drop, think and cancel probes before and after retirement. Both rejected 8/8 with passing unmodified controls. Only a failed test counts, not a failed build.
