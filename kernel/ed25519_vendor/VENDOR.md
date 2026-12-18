# Vendored Ed25519 verifier

The field arithmetic, group arithmetic, scalar reduction, SHA-512, and
reference verifier are derived from `orlp/ed25519` at commit
`b1f19fab4aebe607805620d25a5e42566ce46a0e` (Zlib license; see
`LICENSE.txt`). The vendor code is compiled freestanding with no heap or
system-library dependency. The `fixedint.h` and `portable_types.h` files are
ZeroOS integration adaptations.

ZeroOS's `kernel/ed25519.c` adds strict detached-signature policy on top of
the reference verifier: canonical S, canonical public-key encoding, no
negative-zero point encoding, non-identity public keys, and prime-order
subgroup membership are required. The upstream implementation is retained
under this directory with the local arithmetic adaptations described below.

Local arithmetic adaptations: signed carry left shifts in `fe.c` and `sc.c`
are expressed as multiplication by a positive power of two, using the
upstream limb-bound assumptions. Signed limb packing uses unsigned shifts;
`ge.c` similarly avoids shifting negative signed values. Arithmetic right
shift of negative signed values remains an implementation-defined assumption
of this x86-64/GCC target. These changes require cryptographic review; passing
sanitizers and differential vectors does not establish constant-time behavior
or prove bounds for every input.
