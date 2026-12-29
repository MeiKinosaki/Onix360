# Memory pressure and stall-reduction plan

This document tracks engineering work to reduce memory-related interruptions
and prevent avoidable stalls or crashes when the host is under memory pressure.
It is a work plan, not evidence that these optimizations are already implemented.

## Goals

- Reduce allocator churn and pauses caused by frequent allocation/free cycles.
- Reduce avoidable guest-memory and GPU-resource copies.
- Keep memory use bounded, observable and predictable on low-memory systems.
- Handle allocation failures and resource exhaustion without uncontrolled crashes.
- Preserve Xbox 360 guest-visible memory semantics; host optimizations must not
  silently change guest behavior.

## Work areas

### 1. Allocation and interruption reduction

- Profile allocation frequency, allocation size, lifetime and hot call sites
  before changing allocators.
- Reuse fixed-size objects and buffers where ownership and lifetime are clear.
- Use bounded pools or arenas for short-lived command, descriptor and decode
  data only where profiling demonstrates a benefit.
- Avoid repeated temporary vectors and redundant staging copies in CPU/GPU paths.
- Batch resource creation and destruction where ordering and guest synchronization
  semantics permit.
- Keep allocation on latency-sensitive emulation paths predictable; do not add
  unbounded pools or caches.

### 2. Memory-pressure control

- Establish a configurable host-memory budget, with conservative defaults for
  low-memory machines.
- Track guest RAM, translated code, shader/pipeline caches, textures, frame
  buffers, save states and temporary buffers separately.
- Bound caches by bytes as well as entry count; use deterministic eviction.
- Release reconstructible GPU and decoded-resource caches before essential
  emulator state.
- Reuse frame and staging buffers when safe; avoid retaining obsolete frames.
- Check sizes and arithmetic before allocation, including overflow and
  guest-address range checks.
- Propagate allocation failures through explicit error paths; never continue
  with partially initialized resources.

### 3. Responsiveness and recovery

- Avoid long synchronous cleanup or cache eviction on the emulation thread.
- Perform background cleanup only with explicit ownership and synchronization.
- Add graceful low-memory diagnostics that identify the subsystem and requested
  allocation size without exposing guest data.
- Ensure failed resource creation leaves the previous valid state intact.
- Do not silently discard guest writes, save data or architectural state to
  recover host memory.

## Validation gates

1. Baseline: add counters for allocation count/bytes, peak resident memory,
   cache sizes, eviction counts and time spent allocating/evicting.
2. Stress: run deterministic tests with small memory budgets and forced
   allocation failures.
3. Correctness: verify guest-memory reads/writes, DMA bounds, save/load state
   and resource lifetime under pressure.
4. Performance: compare repeatable workloads before/after; report median and
   tail latency, peak memory and frame-time stalls.
5. Regression: run the full available test suite and host builds; record exact
   commit and CI run. Do not claim a performance improvement without measured
   results.

## Priority order

1. Instrument current allocation and memory use.
2. Fix unbounded growth and unchecked size calculations.
3. Bound shader, texture and decoded-resource caches.
4. Reuse hot-path temporary buffers where profiling supports it.
5. Add low-memory stress and failure-injection tests.
6. Re-profile and tune per platform; keep platform budgets separate.

## Implemented code in this branch

- Physical-memory snapshot capture now accepts a caller-owned destination and
  uses vector assignment so repeated captures can reuse existing capacity.
- Snapshot restore copies into the already-sized live RAM and permission arrays
  rather than assigning vectors and potentially reallocating.
- Physical-memory reads and writes use standard bulk-copy algorithms instead
  of byte-at-a-time loops.
- Page-permission array sizing uses division/remainder rather than
  `size + page_size - 1`, avoiding overflow in the rounding expression.
- Unit coverage checks that repeated capture into a sufficiently sized snapshot
  reuses its byte storage and refreshes its contents.

These changes reduce avoidable host allocations in repeated snapshot capture
and use bulk-copy operations. They do not yet establish lower overall memory
usage or fewer runtime stalls.

### Additional GPU hot-path reuse

- Xenos vertex preparation now keeps the unique-index and prepared-vertex
  scratch vectors on the command-processor instance and clears/reuses them
  across draws. Capacity can therefore be retained between draws rather than
  allocating fresh temporary vectors each time.
- Scratch buffers remain instance-owned (not global), and allocation failures
  still fail the draw cleanly. This assumes command processing for one device
  is single-owner; concurrent calls on the same processor are not made safe by
  this change.



### Owned XEX buffer transfer

- The in-memory XEX parser now accepts its input vector by value and moves it
  into the parsed image. Callers that own a staging vector can pass
  `std::move(buffer)`; callers with an lvalue retain the previous copy-in
  behavior.
- `GameSession::start_xex_bytes` takes ownership by value. ISO and SVOD/GOD
  launch paths transfer their extracted `default.xex` buffers into the session
  instead of retaining one full staging copy while the loader creates another.
- This removes one full-size host-memory copy on those paths. It does not
  reduce the 512 MiB guest RAM reservation, decompression working sets, or
  prove a measured reduction in peak RSS.
- A loader regression test covers ownership transfer and failure atomicity.
  Build and test execution remain pending CI evidence.

## Status and remaining validation

Code and unit-test changes are committed, but the test suite has not been run
for the latest commit (no pull-request workflow run was returned for it).
No measured reduction in memory interruptions, peak memory, stalls or crashes
is claimed. Next steps are to run the memory and GPU tests, add allocation/failure
instrumentation, and then apply bounded budgets to shader/texture caches.


## Bounded Xenos draw preparation

- The Xenos command processor now applies a 4 MiB per-draw logical scratch
  budget before preparing unique vertices. It rejects an oversized source
  index list before copying it, then checks the combined index and decoded
  vertex payload before reserving the prepared-vertex array.
- This is a safety bound on requested working-set payload, not a measurement
  of allocator capacity or total process RAM. It does not cap persistent
  draw-submission vectors, shader programs, texture bindings, or framebuffer
  storage; those require separate budgets.
- Oversized draws fail closed before vertex decoding and framebuffer
  rasterization. The existing scratch vectors are cleared and reused for
  subsequent draws; no global scratch storage is introduced.
- Build, test execution, and low-memory stress measurements remain pending
  until CI or a local test run provides evidence.


## Primary PM4 stream budget

- Both host-owned and guest-memory-aware primary PM4 stream entry points now
  reject inputs larger than 1,048,576 DWORDs (4 MiB) before decoding.
- This complements the existing per-packet bound (16,385 DWORDs), ring
  packet scratch reuse, indirect-buffer aggregate budget (1,048,576 DWORDs),
  and indirect nesting-depth limit (8).
- The limit bounds the input span accepted by one stream execution; it does
  not claim ownership of, or account for, memory allocated by the caller.
- Tests cover rejection by both entry points and acceptance of an empty
  stream. Build and test execution remain pending CI evidence.


## Reusable Xenos GPU save-state snapshots

- Added caller-owned capture overloads for the software framebuffer and Xenos
  command processor. Repeated captures assign into existing vectors, allowing
  their storage/capacity to be reused when the previous snapshot is large enough.
- GPU capture reuses the register array, draw-submission vectors, and nested
  framebuffer pixel/front/depth buffers.
- Framebuffer snapshot shape validation is now a static, allocation-free check.
  GPU restore no longer constructs a second full temporary framebuffer just
  to validate dimensions and vector lengths.
- Capture overloads report allocation/copy failure with false; the existing
  value-returning convenience APIs remain available.
- Tests check stable backing-storage addresses across repeated captures.
  Build/test execution and quantitative peak-memory savings remain pending CI.


## Bounded native shader translation inputs

- Added a shared command-processor limit of 32,768 native shader slots
  (98,304 DWORDs / 384 KiB) and applied it to the public standalone vertex
  ALU, split control-flow/ALU, retained-flow/native-ALU, and native fetch
  loading entry points. The combined native vertex and pixel image loaders
  use the same slot limit.
- The limits are checked before decoder work or intermediate vector creation,
  so callers cannot bypass the combined-image limit by choosing a split API.
- Native fetch translation now converts allocation/decoder exceptions into a
  clean load failure at the command-processor boundary.
- Added regression cases that pass deliberately oversized spans and verify
  rejection without reading their backing data.
- These are defensive input bounds, not proof of reduced peak process memory.
  Build, test execution, CI, and memory measurements remain unverified.


## Reusable native shader translation scratch

- Added caller-owned reuse variants for native ALU translation and native fetch
  decoding. They clear and refill an existing vector, retaining its capacity
  between successful shader reloads instead of allocating a fresh temporary
  vector on each call.
- The command processor now owns reusable ALU-translation and fetch-decode
  scratch vectors and uses them in its native vertex ALU, split vertex
  control-flow/ALU, and fetch-program loading paths.
- Installed vertex/fetch programs remain separate from scratch storage and
  are copied only after successful translation, preserving the active program
  if a new translation fails. The scratch vectors are instance-owned; as with
  the command processor's other mutable execution buffers, concurrent loads
  on the same instance are not supported.
- Added regression checks that repeated ALU translation and fetch decoding
  retain the caller-owned vector storage for same-sized inputs.
- Allocation counts, peak-RAM impact, performance, build, and test execution
  have not yet been measured or validated by CI.

### Reusable pixel-shader decode scratch

- Added a caller-owned control-flow decoder that clears and refills an existing
  vector, retaining capacity across same-sized native control-flow decodes.
  The original decoder remains a transactional compatibility wrapper: failed
  decoding does not replace its caller's prior output.
- The native pixel-shader loader now retains per-command-processor scratch for
  decoded control-flow records, translated flow instructions, and translated
  pixel instructions. Its per-slot ALU translation also reuses the existing
  ALU scratch vector rather than constructing a one-instruction vector for
  every executed ALU slot.
- The installed fragment program remains separate; the scratch vectors are
  copied into the active program only after the load has completed.
- Added tests for repeated control-flow decoding and stable backing storage.
  These are code-level allocation-reuse checks, not runtime allocation or
  performance measurements. Build, test execution, and CI remain unverified.

### Reusable vertex and pixel control-flow translation

- Added reusable translation entry points for pixel EXEC scheduling and
  vertex predicate/EXEC scheduling. Both decode into caller-owned native
  control-flow storage and emit flow IR into caller-owned output storage.
- The native pixel-shader loader now uses the reusable translator directly,
  avoiding a separate duplicate decode before flow translation.
- The complete native vertex-shader loader now retains its decoded control
  records and translated flow IR across reloads; its predicate translator
  also reuses both vectors rather than allocating local native/IR vectors.
- Added repeated-call tests that check stable backing storage for both native
  control-flow records and translated flow instructions.
- These checks establish capacity reuse for the tested inputs only. They do
  not establish lower peak memory, lower allocation counts for every input,
  runtime speedups, or compatibility with commercial games. Build, test
  execution, and CI remain unverified.


### Reusable vertex ALU table during native shader loading

- The complete native vertex-shader loader now keeps its translated ALU table
  and per-slot decoded marks in command-processor-owned vectors. Repeated
  shader loads can reuse their retained capacity instead of creating local
  vectors for the table and marks.
- Each referenced 96-bit ALU slot is translated through the existing reusable
  one-slot translator scratch; the former per-slot temporary instruction
  vector is removed.
- The active vertex program is still installed only after the complete load
  succeeds. Scratch ownership remains per command processor and does not make
  concurrent loads on one instance safe.
- This is a source-level reduction in temporary vector creation. Allocation
  counts, peak RAM, build, tests, CI, and runtime performance have not yet
  been measured or validated.


### Reusable PM4 shader DMA staging

- The guest-memory PM4_LOAD_SHADER path now reads shader DWORDs into a
  command-processor-owned staging vector rather than allocating a new local
  vector for each load.
- The staging vector is resized and reused across loads. The vertex/pixel
  loaders still install translated programs into their separate owned storage,
  so later DMA loads do not overwrite an active shader.
- A failed read returns false; partially read staging data is not installed.
  The retained staging capacity remains bounded by the existing PM4 shader
  input size and native shader slot checks.
- This removes a recurring temporary-vector allocation at source level.
  It does not prove lower total RAM or fewer stalls; build, tests, CI and
  runtime allocation measurements remain pending.


### Command-processor vector memory accounting

- Added read-only memory accounting for the command processor and software
  framebuffer. It sums current element bytes and vector-capacity bytes for
  command-processor buffers plus framebuffer color, front, and depth buffers.
  It reports buffer count and retained capacity slack.
- Tests check the fixed MMIO register vector and a small configured framebuffer
  are represented, and that reserved bytes never report below used bytes.
- This metric deliberately excludes allocator metadata, object padding,
  texture storage, guest RAM, stacks, and all other process memory. It is an
  accounting estimate for the listed vectors, not RSS/working-set measurement
  and not a peak/high-water counter.
- Test source has been updated, but compilation, test execution, CI, and
  runtime measurements remain unverified.


### Xenos texture guest-footprint accounting

- `XenosTexture::guest_storage_bytes()` reports the byte footprint addressed
  by its configured mip levels, including the padded row footprint for native
  Xenos tiled textures. Arithmetic saturates at the 64-bit maximum.
- This value is explicitly a **guest-memory footprint**, not host RAM usage:
  the current texture object keeps a fixed-size descriptor array and reads
  texels through the guest-memory callback. It owns no decoded pixel vector or
  texture cache to include in host allocation totals.
- No texture-cache owner or decoded texture allocation was found in the
  inspected command-processor path, so this change does not fabricate a host
  texture-memory counter or add an alert that cannot be connected to real
  allocations. A host-memory pressure alert remains pending until an actual
  resource owner/cache exists and can report owned capacity.
- Texture sampling tests now assert exact footprints for a linear RGBA8 level,
  an explicit two-level mip chain, a padded Xenos-tiled DXT1 allocation, and a
  padded Xenos-tiled RGBA8 allocation. These tests are added but have not yet
  been compiled or executed.
- Build, tests, CI and runtime measurements remain unverified.


### Bounded control-flow IR reservation

- Native control-flow translation now caps its initial reusable IR-vector
  reservation at 65,536 flow instructions, matching the existing maximum
  accepted flow-program size. Large but valid decoded control streams no
  longer trigger an initial reservation proportional to eight times every
  decoded control record.
- This bounds the initial capacity request for these translation paths; it
  does not by itself cap all subsequent vector growth or prove lower runtime
  memory use. Build, tests, CI and allocation measurements remain pending.


### Sparse native pixel-shader instruction storage

- The native pixel-shader loader now sizes its reusable instruction table only
  through the highest guest slot referenced by supported EXEC/conditional-EXEC
  records, rather than to the full declared shader image length.
- This preserves guest slot indexing while avoiding storage for unused trailing
  microcode slots. The reusable vector may retain its previous high-water
  capacity after a larger shader has been loaded; this is intentional scratch
  reuse, not a guarantee that peak reserved memory is released.
- The loader validates executed ranges before resizing and still installs the
  translated program only after translation succeeds. Build, tests, CI and
  runtime memory measurements remain pending.


### Command-processor texture footprint aggregation

- `XenosCommandProcessor::memory_usage()` now reports the number of configured
  texture slots and the summed guest-memory footprint of those textures.
- These fields are separate from `used_bytes` and `reserved_bytes`: texture
  descriptors read guest memory through callbacks and do not currently own
  decoded host pixel buffers or a host texture cache.
- Regression coverage configures one 1x1 RGBA8 texture and checks the exact
  four-byte guest footprint, then verifies that an additional configured-but-
  uninitialized slot does not inflate the total.
- This is resource-footprint telemetry, not host-RAM pressure detection. Host
  pressure alerts remain deferred until a real host allocation/cache owner can
  expose bounded allocations and a safe eviction/recovery policy.
- Tests have been added but are not claimed as compiled or executed; CI and
  runtime measurements remain unverified.


### Sparse native pixel-shader instruction storage regression coverage

- Extracted the pixel shader's executed-slot extent calculation into a
  side-effect-free helper. It preserves guest slot indices while returning
  only the prefix required by executable control-flow records.
- Added regression coverage for unused trailing slots, a control stream with
  no executable ranges, out-of-image ranges, and EXEC ranges exceeding the
  supported six-slot limit.
- The loader uses this helper before resizing its reusable instruction table.
  This is source-level test coverage; compilation and execution remain pending.


### Reusable PM4 indirect-buffer staging

- Replaced the per-recursion local indirect-stream vector with eight
  command-processor-owned staging vectors, one for each supported nesting
  depth. A parent stream therefore remains intact while a nested stream is
  decoded and executed.
- Each depth retains its capacity for subsequent submissions, avoiding a fresh
  vector allocation on repeated indirect-buffer execution when the prior
  capacity is sufficient.
- All eight staging buffers are included in the command processor's
  `reserved_bytes`/ `used_bytes` telemetry, so retained capacity is visible.
- The existing aggregate indirect-stream limit (1,048,576 DWORDs per
  submission) and nesting-depth limit remain in force. Retained capacities
  across different recursion depths can persist between submissions and are
  reported; this change does not claim a global process-RAM cap.
- Regression coverage submits the same one-DWORD indirect stream twice and
  checks that staging capacity is retained rather than growing on the second
  submission. Tests have been added but not compiled or executed; CI remains
  unverified.


### Pixel-shader program installation by buffer exchange

- The native pixel-shader loader now installs its completed flow and ALU
  vectors by swapping them with the active program vectors, instead of
  copying both complete tables into separately allocated storage.
- The previous active program's buffers become the loader's reusable scratch
  buffers for the next shader load. This avoids a transient duplicate copy
  of the old and new tables and allows capacity reuse across reloads.
- The exchange occurs only after decoding and translation have completed;
  validation failure before installation leaves the active program unchanged.
- Added source-level regression checks for buffer ownership transfer,
  recycling on a subsequent install, and rejection of an empty flow buffer.
  Compilation, execution, CI and peak-memory measurements remain pending.


### PM4 ring-buffer staging failure recovery

- The ring path already used a command-processor-owned packet vector; this
  follow-up makes its failure behavior explicit. If a guest-memory read fails
  partway through packet staging, or packet decoding/execution rejects the
  staged packet, the vector's logical size is cleared while its allocated
  capacity is retained for a later retry.
- The read pointer remains on the packet until the full packet has been read,
  decoded and accepted. The implementation does not promise rollback of
  architectural side effects from commands that have already begun executing;
  the guarantee here is limited to staging/read/decode failure before dispatch.
- Added regression coverage for a transient payload read failure, unchanged
  ring read pointer, successful retry, and stable reserved capacity on a
  repeated same-sized packet. These tests are source changes only; compilation,
  execution, CI and runtime memory measurements remain unverified.


### PM4 shader-load staging failure cleanup

- If a physical-memory read fails while staging a PM4_LOAD_SHADER image, the
  loader now clears the scratch vector's logical size while retaining its
  allocated capacity. A subsequent complete shader load can reuse that
  storage without leaving a partial image visible as staged data.
- The live vertex/pixel program remains untouched because installation still
  happens only after the full image has been read and translated.
- This is a narrow failure-path hardening change; no runtime allocation or
  memory-pressure improvement is claimed until measured. Build and tests
  remain pending.


### Aggregate retained PM4 indirect-buffer capacity

- Added a global retained-capacity ceiling of 1,048,576 DWORDs (4 MiB) across
  all eight recursion-level staging vectors. This is distinct from the
  existing per-submission aggregate read limit: one bounds retained host
  staging capacity, the other bounds guest DWORD traffic for a submission.
- Before a level grows, stale deeper-level buffers are evicted if needed.
  Active ancestor buffers are preserved; if their retained capacity plus the
  requested level cannot fit, the new indirect buffer is rejected safely.
- The current level reserves only when its existing capacity is insufficient.
  The aggregate capacity is checked after reserve; an implementation-specific
  over-allocation that exceeds the ceiling is discarded and the submission
  fails closed.
- Added a regression assertion for the aggregate retained DWORD ceiling,
  plus a nested indirect-buffer case. The nested case checks that a child
  buffer is staged at a distinct recursion level and that the parent stream
  continues to its trailing packet after the child returns.
- Compilation, execution, CI and memory-pressure measurements remain
  unverified; these are source-level checks, not a measured RSS limit.


### PM4 indirect-buffer staging logical-size cleanup

- Each indirect-buffer recursion level clears its logical staging size after
  successful execution and on guest-read, decode, nested-execution, or packet
  failure. Its bounded capacity remains available for reuse.
- Parent levels remain populated while nested levels execute, preserving the
  active recursion frame's command data.
- Added regression coverage for a partial guest-memory read failure: staging
  capacity remains retained while live staging bytes return to baseline.
- This only cleans scratch-buffer state. It does not roll back architectural
  effects from commands already dispatched before a later nested failure.
  Build, test execution and CI remain pending.


### PM4 ring-buffer staging cleanup after dispatch

- The ring-buffer packet scratch vector now clears its logical size after a
  complete packet has been evaluated and dispatched, including indirect-buffer
  dispatch and an unsatisfied non-blocking WAIT_REG_MEM packet. Its capacity is
  retained for the next packet.
- Error returns from WAIT evaluation and indirect-buffer execution also clear
  the ring packet staging size. The existing partial-read and packet-decode
  cleanup remains unchanged.
- Clearing occurs only after the packet payload is no longer consumed by the
  command processor or its callbacks. WAIT packets that are not yet satisfied
  still leave the guest RPTR on the same packet, preserving retry semantics.
- Added a regression assertion that successful ring processing returns the
  vector-backed logical-byte accounting to its pre-staging baseline while
  keeping reserved capacity. Build, test execution, CI and runtime allocation
  measurements remain unverified.


### Single-decode PM4 ring dispatch

- The ring-buffer consumer already decodes each staged packet to identify
  WAIT_REG_MEM and indirect-buffer commands. For ordinary packets it now passes
  that existing Pm4PacketView directly to the memory-aware packet dispatcher,
  instead of calling the stream executor and decoding the same packet again.
- DRAW_INDX and shader-load packets still use the same memory-aware handlers;
  ordinary packet validation and command semantics remain in
  execute_packet_with_memory/execute_packet. WAIT and indirect-buffer special
  handling is unchanged.
- This removes a redundant packet-header/payload decode pass per ordinary ring
  packet. It does not remove the ring staging copy required for guest-memory
  callbacks and wraparound handling, and no runtime speedup is claimed.
- Source inspection confirms Pm4PacketView payload is a span into the staging
  vector, so dispatch completes before ring_scratch_ is cleared. Build, tests,
  CI and performance measurements remain unverified.


### Nested PM4 indirect-buffer read-failure retry

- Added a nested-indirect regression where the parent stream is staged, the
  child-buffer guest-memory read fails once, and the same top-level submission
  is retried successfully after the reader recovers.
- The test checks that the failed nested submission returns both indirect
  staging levels to their baseline logical-byte accounting while retaining
  their allocated capacity, then confirms the retry completes all parent and
  child reads. The parent includes a trailing NOP so successful nested return
  also exercises continuation of the parent stream.
- This tests staging cleanup and retry after a child read fault; it does not
  claim rollback of commands already dispatched before a later nested failure.
  Compilation, execution and CI remain unverified until a workflow reports
  results for this commit.

### Reusable DRAW_INDX submission staging

- The command processor now keeps a second `DrawSubmission` as reusable staging.
  Its index list and assembled triangle/line/point/adjacency vectors are cleared
  and refilled on the next packet, retaining capacity across draws.
- A fully validated submission is exchanged with the active `last_draw_`
  only at commit time. Until then, a malformed packet or failed guest-memory
  read leaves the previously published draw intact.
- The staging submission's vector capacities are included in
  `memory_usage().reserved_bytes` and `used_bytes`; the accounting remains
  limited to vector element storage, not allocator overhead or process RSS.
- Regression coverage checks that repeated same-sized DRAW_INDX submissions
  preserve index interpretation and stop growing retained vector capacity
  after warm-up. Compilation, execution, CI and runtime allocation/performance
  measurements remain unverified.


### PM4 indirect-buffer recursion-depth boundary

- Added a generated guest-memory chain that reaches exactly eight nested
  indirect-buffer levels and verifies that the deepest one-DWORD command runs.
- Added the matching nine-level chain and verifies rejection at the configured
  depth boundary before any DWORD from the ninth level is fetched.
- The checks exercise the existing recursion guard and guest-read boundary;
  they do not imply broader PM4 conformance or runtime performance gains.
  Compilation, execution and CI remain unverified until workflow evidence is
  available for the resulting commit.


### Alternating PM4 indirect-buffer staging pressure

- Added a generated eight-level nested workload whose per-level stream sizes
  change across four consecutive submissions. This exercises retained staging
  capacities at multiple recursion depths rather than checking only a single
  one-DWORD buffer.
- After each completed submission, the regression checks that logical staging
  bytes return to the pre-test baseline and that the aggregate retained
  command-processor vector capacity delta remains at or below 4 MiB.
- The test uses small deterministic streams to cover capacity reuse and
  accounting without attempting a near-limit allocation. It does not measure
  process RSS, allocator overhead, peak memory, or prove behavior under actual
  system-wide memory exhaustion. Compilation, execution, and CI remain
  unverified.

### Reusable native VFETCH layout staging

- Automatic vertex-layout construction no longer creates a fresh local vector
  of three-DWORD VFETCH descriptors for every indexed draw. The command
  processor owns a reusable descriptor scratch vector, clears it before each
  layout build, and retains capacity for subsequent draws.
- Descriptor staging is included in the command processor's vector memory
  accounting. A regression repeats a native VFETCH indexed draw and checks
  that guest vertex reads still occur while aggregate reserved vector capacity
  does not grow after the first draw.
- This reduces one repeated host allocation opportunity in automatic layout
  construction. It does not remove vertex decoding, shader execution, or
  raster work. Compilation, test execution, CI and runtime performance
  measurements remain unverified.


### PM4 indirect-buffer stale-capacity eviction

- Added a regression that first warms all eight recursion-level staging vectors
  with a nested chain, then submits a 900,000-DWORD shallow indirect stream.
- The shallow request requires more retained capacity than the warmed root
  buffer and must reclaim inactive deeper-level allocations before staging.
  The test verifies the complete guest stream is read and dispatched, and
  logical staging bytes return to the pre-submission baseline.
- This exercises inactive-buffer eviction with a large deterministic request;
  it does not simulate allocator failure or system-wide memory exhaustion.
  Compilation, execution, and CI remain unverified.

### Avoid repeated guest-vertex copies during rasterization

- The prepared-vertex lookup now returns a pointer to the sorted reusable
  prepared record instead of copying both its guest-space and clip-space
  structures for every primitive index.
- Triangle assembly copies only the clip-space values required by clipping;
  line and point paths read the prepared clip-space record by const reference.
  Vertex fetch, shader execution, transform, index order, clipping and raster
  operations remain unchanged.
- This removes redundant structure copies for shared and repeated indices.
  It does not reduce the number of unique vertex fetches or shader executions,
  and no runtime speedup or memory reduction is claimed without measurement.
  Existing automatic native-VFETCH regression coverage remains in place;
  compilation, test execution and CI are unverified.

### Bounded cache for prepared vertex lookups

- Added a fixed 64-entry direct-mapped cache in the draw-local rasterization
  path. Repeated or nearby primitive indices can reuse a prepared-vertex
  pointer instead of repeating a binary search over the sorted unique list.
- Cache collisions are verified against the full guest vertex index; misses
  fall back to the existing binary search, preserving correctness for sparse
  and arbitrary 32-bit indices. The cache is stack-resident and has fixed size,
  so its memory use does not scale with guest index values or draw size.
- This is a locality optimization, not a measured speedup. The existing
  automatic native-VFETCH test covers the rasterization path, but does not
  establish a hit-rate or performance gain. Compilation, execution and CI
  remain unverified.


### Active-ancestor budget rejection and retry

- Added a regression that first retains a 900,000-DWORD root staging capacity.
  A later nested submission asks for a 200,000-DWORD child while that root
  allocation is active; the aggregate retained-capacity check must reject the
  child before reading its guest payload or allocating another staging vector.
- The test checks that logical staging returns to zero and reserved capacity
  does not grow after rejection. It then retries with a 64,000-DWORD child,
  which fits alongside the retained root capacity, and verifies successful
  completion and the 4 MiB aggregate limit.
- This tests deterministic budget rejection and recovery, not injected
  std::bad_alloc or real system-wide memory exhaustion. Compilation,
  execution, and CI remain unverified.


### Cross-draw prepared-vertex cache safety audit

- Audited the vertex preparation path before attempting to reuse decoded or
  shader-transformed vertices across separate draws. The current draw path
  reads guest vertex data through a callback and has no guest-memory generation
  counter or invalidation notification tied to writes in the inspected
  command-processor interface.
- The prepared result also depends on the active vertex layout, selected vertex
  program or control-flow program, shader state/constants, and transform state.
  The current interfaces do not expose one complete immutable cache key or a
  reliable epoch covering every dependency.
- Therefore no cross-draw cache was introduced: comparing only addresses,
  indices, or partial shader state could return stale vertex results after a
  guest write or state change and silently corrupt rendering.
- The existing per-draw unique-index preparation and fixed 64-entry lookup
  cache remain the safe reuse boundary. A future cross-draw cache requires
  explicit guest-memory write generations plus a complete vertex-pipeline
  state generation/key, and regression tests that mutate each dependency
  between otherwise identical draws.
- This is an implementation-safety decision, not a performance improvement.
  No build, test execution, CI run, benchmark, or gameplay compatibility is
  claimed by this audit.

### Direct construction of prepared vertices

- The draw-preparation loop now default-constructs each `PreparedVertex`
  directly in the already-reserved reusable destination vector, then fills
  its index, guest attributes and clip-space result in place.
- This avoids creating and moving a full temporary `PreparedVertex` for every
  unique guest index. The existing preflight budget check and reserve remain
  before decoding, and the source-index ordering, unique-index semantics,
  guest reads, shader execution and rasterization are unchanged.
- The existing native-VFETCH rasterization regression exercises this path.
  No new test was added specifically to count object moves, and no runtime
  speedup or allocation reduction is claimed without measurement.
  Compilation, test execution and CI remain unverified.

### Single-pass ordered-index detection and adjacent duplicate compaction

- Replaced the separate sortedness scan and duplicate-removal pass with one
  forward pass that detects inversions while compacting adjacent duplicate
  indices in place.
- Already ordered input now completes index preparation in that pass. For
  unordered input, only the compacted prefix is sorted, followed by a final
  unique pass to remove duplicates that were separated in the original list.
- The source draw indices remain untouched; the scratch list still becomes
  sorted and unique before vertex preparation, preserving binary-search lookup
  and the primitive's original index order during rasterization.
- No additional scratch buffer or hash table is introduced. This changes CPU
  work, not the existing 4 MiB logical draw budget. Compilation, execution,
  benchmarks, CI and gameplay remain unverified.


### Direct regression coverage for vertex-index canonicalization

- Extracted the in-place sorted/unique preparation into a small reusable helper
  used by the indexed-draw preparation path.
- Added deterministic checks for ordered input with adjacent duplicates,
  unordered input with both adjacent and separated duplicates, all-equal
  input, empty input, and a singleton. The checks also verify whether the
  helper correctly reports an originally nondecreasing sequence.
- These tests validate the helper's output contract and edge cases; they do
  not establish GPU hardware conformance or a runtime performance gain.
  Compilation, execution, CI, benchmarks and gameplay remain unverified.


### Active draw buffers included in GPU memory accounting

- Corrected `XenosCommandProcessor::memory_usage()` to include the retained
  active `last_draw_` submission's index, triangle, line, point and adjacency
  vector capacities, in addition to the existing staging submission and
  per-draw scratch buffers.
- Added a regression assertion that the reported reserved host bytes cover the
  capacities of all five active draw vectors after repeated indexed draws.
- This improves accounting visibility; it does not reduce allocations or
  actual memory use. The counters still exclude allocator overhead, object
  padding and total process resident memory. Compilation, test execution, CI,
  benchmarks and gameplay remain unverified.


### Bounded retention for idle PM4 staging buffers

- Added a reusable `trim_idle_scratch` helper that releases vector capacity only
  when the buffer is logically empty and its retained element storage exceeds
  the caller's byte ceiling. A nonempty buffer is never modified.
- PM4 shader-image staging is now cleared after translation completes and keeps
  at most 256 KiB of idle vector capacity. Failed guest reads and failed staging
  resizes also clear and apply the same retention policy.
- PM4 ALU-constant DMA staging keeps at most 64 KiB of idle capacity after
  success, source-read failure, destination-write failure, or resize failure.
  The transactional register update behavior is unchanged.
- Added direct helper tests for capacity below/at the byte threshold, capacity
  above the threshold, and a nonempty buffer whose capacity exceeds the limit.
- Installed shader programs and shader-translation scratch buffers are not
  passed to this trimming policy: active program storage must remain live, and
  translation scratch lifetime spans several early-return paths that require a
  separate lifecycle audit before safe eviction can be added.
- These are source-level changes. Compilation, test execution, CI, RSS/peak
  memory measurements, and gameplay remain unverified. The limits apply only
  to the two idle staging vectors above, not to total process memory.


### Aggregate retention budget for native shader translation scratch

- Added a scope guard to the native pixel, native vertex (combined, split and
  ALU-only), and native fetch loaders. On every return path, it clears only the
  translation/decode scratch vectors after the loader has finished consuming
  them. Installed vertex, pixel and fetch programs remain in their separate
  live-program vectors and are not cleared by this guard.
- The guard applies a shared **1 MiB aggregate capacity ceiling** across the
  eight idle translation/decode scratch vectors. Small allocations remain
  reusable; a vector whose retained capacity would exceed the remaining budget
  is released. The budget is for idle vector element storage only, not total
  GPU memory or process RSS.
- Fragment flow/ALU scratch can receive the previous installed program storage
  during the existing swap-based install. The scope guard clears that returned
  old storage only after the new program has been installed, so the active
  program is preserved while oversized obsolete storage is eligible for trim.
- Added a regression assertion around native VFETCH loading: the installed
  decoded fetch program remains present while logical used-byte accounting
  shows no duplicate decode scratch retained after the call.
- The earlier statement that translation scratch was not yet trimmed describes
  the previous staging-buffer step; this section records the subsequent
  implementation. Compilation, test execution, CI, peak-RAM measurements and
  gameplay remain unverified.

### Shared transaction for control-flow ALU execution

- `execute_control_flow()` already snapshots the complete shader `State`
  and `FlowState` so malformed translated flow can roll back all partial
  register, export, scalar-PS, instruction-budget and control-stack changes.
- Control-flow ALU steps now call the shared internal executor with its
  per-instruction transaction disabled. The outer flow transaction remains the
  single rollback boundary for the whole control-flow call; ordinary public
  `execute()` calls still create their own state snapshot and retain their
  all-or-nothing behavior.
- The internal transaction stores its snapshot in an optional and only
  constructs it when transactional execution is requested. The control-flow
  ALU path therefore avoids copying the full shader state again for every
  single ALU instruction.
- Added a direct success regression alongside existing rollback-after-ALU,
  resumable-budget-yield, and ordinary-execute rollback checks.
- This removes redundant state copies in source; no profiler, benchmark,
  allocation trace, build, test execution, CI result, peak-RAM measurement or
  gameplay validation has yet established a measured runtime gain.

### Disposable-state execution for the vertex shader hot path

- The vertex pipeline initializes a local shader `State` from the
  configured vertex state for each unique vertex. If shader execution fails,
  `decode_vertex` returns failure and the local state is discarded; it
  is never published back to the command processor.
- Added `execute_discard_on_failure()` for this explicit ownership
  contract. It runs the same instruction validation and ALU implementation as
  the normal executor, but does not take a second full-state snapshot for
  rollback. The vertex shader path now uses this API.
- The ordinary `execute()` entry point remains transactional. Native
  control-flow execution continues to rely on its outer `FlowTransaction`
  while invoking the shared internal executor without a nested per-instruction
  snapshot.
- Added a scalar-ALU regression comparing successful disposable-state execution
  with the normal transactional path, including register output and instruction
  budget.
- This removes one redundant full-state copy for each unique vertex whose
  vertex shader uses the non-control-flow executor. The initial local-state
  copy from configured vertex constants/registers remains necessary to isolate
  per-vertex mutations. No benchmark, profiler, build, test execution, CI,
  memory measurement or gameplay validation has yet quantified the gain.

### Validate vertex layout once per draw

- The vertex layout is immutable during `render_last_draw()`. It is now
  validated once before vertex preparation instead of repeating the full
  element/stream/range validation for every unique vertex.
- Added `fetch_validated()` and `transform_validated()` batch
  entry points. The existing checked public APIs remain available and preserve
  their original validation behavior; the command processor uses the batch
  variants only after validating the layout at draw entry.
- Added equivalence regressions comparing checked and validated fetch/transform
  outputs for a bounded Float32x4 position stream.
- This removes repeated layout-validation loops from the per-vertex hot path.
  Guest memory reads, element decoding, shader execution, matrix transform,
  clipping and rasterization are unchanged. No build, test execution, CI,
  benchmark or gameplay validation has yet measured the performance effect.

### Trivial homogeneous clipping fast paths

- Triangle clipping now computes six-plane outcodes while performing its
  existing finite-coordinate validation. If all three vertices are outside
  the same plane, it returns a successful empty result; if all are inside,
  it copies the original three vertices directly and skips polygon clipping.
- Line clipping uses the same outcode test after its existing full vertex and
  attribute finite checks. Fully outside lines are rejected immediately;
  fully inside lines copy their endpoints without interpolation.
- Triangles and lines crossing one or more planes still use the original
  clipping/interpolation algorithm. Draw order, polygon fan order, clip-plane
  comparisons, and interpolation arithmetic are unchanged on that path.
- Added regressions for trivial triangle/line accept and reject cases. These
  tests are committed but have not been executed. No benchmark, build, CI or
  gameplay validation has been recorded; performance impact remains unmeasured.

### Reuse viewport transform across a draw

- Added `ScreenTransform`, built once after draw-entry layout validation.
  It stores viewport origin/extent as floats and the depth range, avoiding
  repeated layout validation and repeated integer-to-float conversions for
  every clipped triangle vertex, line endpoint and point.
- The precomputed overload retains the original perspective divide and
  screen-coordinate arithmetic order. The original layout-based `to_screen`
  remains as a checked wrapper for other callers.
- `render_last_draw()` now reuses one transform for all primitives in
  that draw. Clipping, reciprocal-W values passed to rasterization, primitive
  ordering and interpolation are unchanged.
- Added an exact-equality regression between checked and precomputed viewport
  conversion. The test is committed but not executed. No build, benchmark,
  CI or gameplay validation is recorded; measured speedup is unknown.

### Hoist triangle raster edge setup per scanline

- The interpolated software triangle rasterizer now calculates the two edge
  direction vectors once per triangle rather than subtracting endpoint
  coordinates for every covered candidate pixel.
- Pixel-center Y values and the two edge Y offsets are computed once per
  scanline. The framebuffer row base is also computed once and reused for
  pixel addressing.
- Edge evaluation keeps the original multiplication/subtraction order and
  barycentric normalization; coverage rules, interpolation, depth, blending
  and fragment callbacks are unchanged.
- Added a regression that checks a known interior pixel after rasterization.
  This source-level test is committed but has not been executed. No build,
  benchmark, CI or game rendering validation is recorded; speedup remains
  unmeasured.

### Share perspective coefficients across interpolated attributes

- The triangle rasterizer now computes the three barycentric-times-reciprocal-W coefficients once for each depth-eligible pixel. The same coefficients and reciprocal-W denominator are reused for all four color components and, when a fragment callback is active, all four texture-coordinate components.
- This removes repeated coefficient multiplications from the per-component color/UV interpolation loops. Coverage edge evaluation, top-left ownership, barycentric weights, depth interpolation and early depth rejection remain unchanged. The arithmetic grouping for perspective interpolation is algebraically equivalent but can differ in floating-point rounding; existing color/UV fragment tests remain the regression coverage and should be run on the supported toolchains.
- This is a source-level optimization only. No benchmark, build, test execution, CI result, memory measurement or gameplay validation is claimed; any runtime gain remains unmeasured.

### Reject occluded unshaded pixels before perspective interpolation

- For the unshaded triangle path only, the existing depth comparison now
  happens before reciprocal-W validation and per-channel perspective-correct
  color interpolation. Pixels that already fail the depth test skip those
  calculations entirely.
- Fragment-shader paths retain their prior ordering: callbacks still run
  before the fragment depth decision, preserving discard and depth-export
  behavior.
- The unshaded channel conversion helper is now created only after the
  fragment-shader path has been bypassed. Color interpolation expressions,
  clamping, blending and depth writes are unchanged for passing pixels.
- Added a regression covering an occluded triangle pixel. The test has not
  been executed. No build, benchmark, CI or gameplay validation is recorded;
  the number of avoided interpolations depends on overdraw and is unmeasured.


### Hoist fragment-callback selection out of the pixel loop

- The interpolated triangle rasterizer now determines once per primitive whether either fragment callback is present. The invariant pointer-presence check is no longer repeated for every candidate pixel.
- Pixel coverage, edge evaluation, barycentric weights, interpolation arithmetic, depth-test ordering, callback invocation and framebuffer writes are unchanged.
- This is a small source-level hot-loop cleanup. No runtime gain is claimed; build, tests, benchmark and gameplay validation remain unverified for this change.


### Hoist triangle blend-state lookup out of the pixel loop

- The interpolated triangle rasterizer snapshots the framebuffer's alpha-blend enable flag once per primitive and uses that local value in both shaded and unshaded pixel paths.
- This removes repeated member-state reads from the per-pixel paths. Blending formulas, source/destination channels, depth decisions and write ordering are unchanged.
- This is a source-level cleanup only. No measured speedup is claimed; build, tests, benchmark, CI and gameplay validation for this change remain unverified.


### Use row-local framebuffer pointers in triangle rasterization

- Each triangle scanline now derives pixel and depth row pointers once from the row base. The inner loop indexes those rows by the already-bounded X coordinate instead of rebuilding a full framebuffer offset for every color/depth access.
- The scanline base, coverage equations, top-left edge ownership, interpolation, depth comparisons, blending and pixel values are unchanged; this does not introduce incremental floating-point edge stepping.
- Existing framebuffer regression coverage includes triangle interiors, shared edges, reversed winding, interpolation, blending paths and depth rejection. Those tests have not been run for this commit; no build, benchmark, CI or gameplay result is claimed.


### Streamline nearest-neighbor framebuffer blits

- The RGBA8 blit path now computes each destination row pointer and source row pointer once, then writes through row-local pointers rather than rebuilding full two-dimensional offsets for every pixel.
- Horizontal nearest-neighbor source coordinates use an integer numerator advanced by source width. For each X, integer division by destination width yields the same floor(X * source_width / destination_width) mapping as the previous multiplication-and-division expression.
- The source snapshot for overlapping self-blits, clipping bounds, validation, and source/destination pixel semantics are unchanged. No build, tests, benchmark, CI or gameplay validation is claimed for this change.

### RGBA8 blit coordinate regressions

- Added source-level framebuffer cases for non-integral nearest-neighbour upscaling
  (3x2 to 5x3) and downscaling (5x4 to 3x2). They compare every destination
  pixel against the exact floor-based source-coordinate mapping.
- Added a clipped destination case that verifies the source mapping remains
  relative to the requested full destination rectangle when the right and
  bottom edges extend beyond the framebuffer.
- Existing overlapping self-blit coverage remains in place. These tests have
  been added to the C++ test source but have not been compiled or executed.
  No CI result, benchmark, performance gain, or game-rendering validation is
  claimed.

### Process texture guest bytes in aligned DWORD chunks

- `XenosTexture::read_guest_bytes` now processes each aligned guest DWORD
  as one chunk, extracting up to four consecutive output bytes before moving
  to the next word. This replaces per-byte address alignment/cache checks
  with one bounded chunk calculation per guest DWORD.
- Unaligned reads still fetch every required aligned DWORD exactly once, keep
  the existing big-endian byte extraction order, and fail if the requested
  range crosses the 32-bit guest address limit or the reader rejects a word.
- Added a regression for a four-byte RGBA8 texel beginning at an unaligned
  guest address; it checks exact channel values and exactly two DWORD callback
  reads. Existing aligned RGBA8 and compressed-block read-count cases remain.
- Source and test changes are committed but have not been compiled or run.
  No callback-latency benchmark, runtime speedup, CI success, or game texture
  compatibility is claimed.

### Reuse guest DWORD reads within one texture sample

- Added a fixed-size, stack-local guest read cache to each sample_level operation. Reads of the same aligned guest DWORD during nearest or bilinear filtering reuse the value already fetched for that sample.
- The cache is scoped to one mip-level sample only; it is discarded before the next public texture sample, so guest writes between samples cannot leave stale cached texture data.
- The 16-entry bound covers the aligned DWORDs needed by the four bilinear taps, including taps crossing compressed-block boundaries. Cache misses still use the configured guest-memory callback, and failed reads still abort sampling.
- Added DXT1 and DXT5 bilinear regressions asserting that four taps inside one compressed block invoke the guest reader only twice and four times, respectively, rather than rereading that block for each tap.
- Source and test changes are committed but have not been compiled or run. No runtime speedup, callback-latency measurement, CI success, or game texture compatibility is claimed.

### Reuse decoded DXT palettes within one texture sample

- Extended the sample-local guest-read scratch cache with four bounded decoded-block entries, keyed by guest block address and texture format.
- DXT1 colour palettes are now expanded once per compressed block during a single sample_level operation. DXT3/DXT5 colour palettes are likewise reused, and DXT5 alpha interpolation tables are reused for subsequent taps in the same block.
- The decoded entries are stack-local to one mip-level sample and are never retained across calls, so guest-memory writes between samples cannot leave stale decoded colours or alpha.
- Existing bilinear callback-count regressions exercise four taps in one DXT1/DXT5 block; an additional DXT5 bilinear output assertion checks that the cached palette path preserves the expected red colour and opaque alpha.
- These changes and tests are committed but have not been compiled or executed. No performance gain, timing, CI success, or game compatibility is claimed.


### DXT5 guest-write cache invalidation regression

- Added a regression that samples a DXT5 block, changes its guest colour endpoint,
  and samples again through the same configured texture object.
- The second sample must observe the new blue endpoint and perform four fresh
  DWORD reads. This verifies that decoded-block and guest-DWORD caches do not
  survive beyond one sample operation; no cross-call stale texture data is kept.
- The regression is added but has not been compiled or executed. CI status must
  be checked against the resulting commit; no runtime or performance claim is made.


### DXT3 bilinear block-reuse regression

- Added a DXT3 bilinear test with all four taps inside one compressed block.
- The test checks that the block is fetched as four DWORDs total and that
  interpolated explicit alpha remains normalized to the [0, 1] range.
- This complements the DXT1 and DXT5 same-block read-count checks. The test is
  added only; compilation, execution, CI success and performance measurements
  are not claimed.


### Direct decoding for aligned RGBA8/BGRA8 texels

- Aligned 32-bit RGBA8 and BGRA8 reads now decode the callback's guest DWORD
  directly, avoiding the temporary byte array and the generic byte-extraction
  loop. Big-endian guest byte order and BGRA-to-RGBA channel reordering are
  preserved.
- Unaligned texels continue through the existing bounded byte-range reader;
  sample-local DWORD reuse and callback failure behavior remain unchanged.
- Added a 2x2 unaligned RGBA8 bilinear regression. Its four taps overlap five
  aligned guest DWORDs; the test checks interpolated RGBA values and that each
  DWORD is fetched only once. Existing BGRA8 coverage exercises aligned
  channel reordering.
- These are source and test changes only. Compilation, test execution, CI,
  benchmarks, memory measurements and game compatibility remain unverified.


### Nested shader control-flow regression

- Added a translated-flow regression that calls a subroutine containing a
  two-iteration outer loop and a three-iteration inner loop.
- The test verifies six ALU executions, correct return to the caller, cleared
  call/loop stack depths, the final program counter, and exact shader/flow
  budget consumption.
- This strengthens source-level coverage of the existing bounded control-flow
  interpreter; it does not add native Xenos microcode decoding or establish
  game compatibility. Compilation, execution, CI and performance measurements
  remain unverified.


## Large-game media compatibility target (8.5 GB, 10 GB, 15 GB, 20 GB and beyond)

The compatibility target is to load and run Xbox 360 titles whose complete disc/content
containers exceed 8.5 GB, 10 GB, 15 GB, 20 GB, and larger sizes, without an arbitrary
2 GiB whole-container ceiling. This is a target, not a claim that these sizes or all
commercial titles currently work.

### Required architecture

- Separate the size and address limits of each layer: physical media/container, extracted
  XEX payload, decompressed PE image, guest virtual/physical memory, and host working set.
  A 20 GB ISO does not imply a 20 GB guest executable image or a need to allocate 20 GB
  of host RAM at once.
- Keep metadata inspection bounded and independent of whole-container allocation.
- Add random-access, 64-bit-offset media readers for ISO and SVOD/GOD containers; validate
  sector arithmetic, file extents, directory records, content tables and all offset/length
  additions before seeking or reading.
- Mount/extract default.xex and game assets on demand. Avoid extracting an entire disc
  into RAM; use bounded read windows and a bounded cache with deterministic eviction.
- Preserve support for the existing XEX Normal block chain and its SHA-1 authentication.
  Because the current LZX backend can seek within its input, do not replace its input with
  a forward-only stream until a seek-capable bounded source or authenticated spool is
  implemented and tested.
- Replace the current full-container vector load path with a seekable file-backed XEX
  source and bounded transform stages. Decryption, block authentication, decompression,
  page-hash validation and PE mapping must complete successfully before guest-visible
  memory is committed.
- Make resource budgets configurable per subsystem and platform. Reject requests that
  exceed the configured host budget cleanly; do not silently remove bounds or attempt
  allocations likely to exhaust the host.
- Support multi-disc identity, disc-change events and session continuity only after the
  media layer can identify and mount each volume correctly.

### Acceptance matrix

| Test fixture / media size | Required evidence |
|---|---|
| 8.5 GB | Open, enumerate, mount, locate default.xex, load and run a validated test title |
| 10 GB | Same, including 64-bit offsets and bounded memory use |
| 15 GB | Same, including random seeks across large extents |
| 20 GB | Same, including directory/content metadata beyond 4 GiB where format permits |
| Larger than 20 GB | Same; no arbitrary fixed container-size ceiling |
| Multi-disc title | Disc swap, correct volume identity, preserved session/save state |

For each size, CI must include sparse and populated synthetic images, malformed metadata,
truncated reads, integer-overflow boundaries, out-of-range extents, allocation-failure
injection and hash-corruption cases. A synthetic container passing these tests proves
container handling only. A commercial title counts as compatible only after a recorded
successful boot and meaningful gameplay test on a named commit/build.

### Current limitations and next implementation gates

- XexImageLoader::inspect(path) reads a bounded header window and can inspect a large
  container, but read_complete_diagnostic still allocates the entire XEX file in one
  vector. Its default LoadLimits is 2 GiB; raising that value is not a safe substitute
  for bounded/file-backed loading.
- The Normal/LZX path still stages the compressed block stream and decoded image in
  vectors. The LZX library input abstraction supports seek operations, so incremental
  decoding requires a seek-capable source and must preserve complete-block SHA-1 checks.
- The PE mapper and guest memory have their own image-size/address constraints. Those
  must remain explicit and must not be confused with the size of an ISO/GOD container.
- No claim is made here that 8.5 GB, 10 GB, 15 GB, 20 GB, or all commercial games have
  been loaded or played successfully. Each acceptance row remains pending until CI and
  runtime evidence are attached.