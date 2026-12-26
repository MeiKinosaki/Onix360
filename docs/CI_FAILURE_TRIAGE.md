# CI failure triage

## Run 51972403113 — commit 6e27785

The Linux job configured and compiled successfully, then CTest reported 9 failing test executables out of 73. The three indexed floating-point checks for STFDX/LFDX/LFDUX with MSR[FP] clear were no longer among the failures after the fixture explicitly cleared MSR[FP].

The following follow-up commits on this branch address specific test-fixture/assertion defects found in that run:

- `df45803`: corrects LMW boundary and unmapped HTAB fixtures.
- `6d317c7`: isolates the user PP=10 mapping from an existing PTE.
- `639af51`: avoids asserting a framebuffer pixel on an uncovered triangle edge.
- `c2ea7c9`: checks the segment N-bit data-access case on the valid PP=10 page.

These changes are source changes only until a new CI run validates them. They do not establish that the remaining failures are fixed.

## Remaining validation required

The 6e27785 Linux report also listed failures in Xenon core/memory integration, Xenos command processing, PowerPC exception delivery, Xenon save-state handling, XEX PE mapping, XEX import dispatch, and synthetic XEX boot. The current branch head must be rebuilt and the complete CTest suite rerun on both Windows and Linux. No release/version milestone is accepted until both jobs pass.
