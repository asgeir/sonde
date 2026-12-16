# 0113: Naming a member-function slot

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Name a queued member-function slot (0113)" (2026-12-14) |
| **Updates** | [0103](0103-slots-in-signal-traces.md) (section 3: what a queued delivery to a slot object is called) |
| **Related** | [0086](0086-traces-in-the-order-signals-began.md) (copying a private layout, checked by a test), [0016](0016-main-thread-stack-samples.md) (naming an address as a stack sample does) |

## Summary

With `slots`, a queued delivery to a functor connection names the slot by the slot
object's function, `QCallableObject<Func, …>::impl`. For a lambda that is enough ("lambda
in Player::setup()"), but for a member-function pointer it is one function per type, so
`connect(scaler, &Stage::output, buffer, &Stage::input)` reads "a member function of
Player::Stage", never `input`. This reads the member-function pointer the slot object
stores after its header, at an offset checked at run time against a connection whose
function Sonde knows, and names its address as a stack sample names a frame:
`Player::Stage::input(QVideoFrame const&)`.

## Motivation

Found checking 0103 on stream-player ([rough edges](../rough-edges.md), 2026-12-13): every
stage connects `&Stage::output` to the next stage's `&Stage::input`, queued across
threads, and each delivery said only "a member function of Player::Stage". The class is
right, and the function is the one thing an agent wants: which slot ran, so it can read
it.

Goals:
- A queued delivery to a member-function pointer names the member function, wherever its
  address can be named.
- Nothing is read until a check at run time has shown where the pointer is, as for
  `QMetaCallEvent` (0103, section 3); a Qt that lays it out otherwise keeps today's name.
- Read as bytes, never through a cast to a class the object isn't (the lesson of "Read a
  queued call's fields as bytes, not through a cast", 2026-12-14).

Non-goals:
- Direct calls to member-function pointers: they call no hook (0103, section 8, and its
  rough edge). This only names what is already recorded.
- A lambda's name: its function is already the lambda's own.

## Prior art

### The MCP specification

Not applicable: no tool, argument or result field changes. The delivery's `function`
keeps its shape, a name or `{module, offset}`; only which function it names changes.

### Other prior art

- **Qt's `QObject::dumpObjectInfo()`**
  ([qobject.cpp](https://github.com/qt/qtbase/blob/dev/src/corelib/kernel/qobject.cpp)):
  prints "<functor or function pointer>" for an outgoing connection to a slot object, and
  "<unknown>" for an incoming one. Qt itself doesn't name them. *Nothing to use;* it
  confirms the gap.
- **GammaRay** ([KDAB/GammaRay](https://github.com/KDAB/GammaRay)) lists connections; how
  it names a functor connection wasn't found in its sources. *Not checked further.*
- **The Itanium C++ ABI, 2.3.2**
  ([member function pointers](https://itanium-cxx-abi.github.io/cxx-abi/abi.html#member-function-pointers)):
  `struct { fnptr_t ptr; ptrdiff_t adj; }`; for a non-virtual function, `ptr` is its
  address; for a virtual one, 1 plus its v-table entry offset. *Used* (x86-64 Linux and
  macOS).
- **The ARM 64-bit C++ ABI, 4.2.1**
  ([cppabi64](https://github.com/ARM-software/abi-aa/blob/main/cppabi64/cppabi64.rst)):
  on AArch64, `adj` is twice the adjustment, plus 1 if the function is virtual, and `ptr`
  is the v-table offset as it is. *Used* (Apple silicon, AArch64 Linux): the same first
  word for a non-virtual function, a different test for a virtual one.
- **MSVC** has no published ABI; its member-function pointer starts with a code address
  in every form (the function, or a "vcall" thunk for a virtual one), followed by
  adjustments for multiple or virtual inheritance. *Used* only through the run-time check
  (D1), which compares bytes rather than assuming a form.
- **Qt's `qobjectdefs_impl.h`** (public, Qt 6.8 to 6.12): `QCallableObject<Func, …>`
  derives from `QSlotObjectBase` (`QAtomicInt m_ref; ImplFn m_impl;`) and then from
  `CompactStorage<Func>`, which holds the functor as its member: so the pointer follows the
  header, at its alignment. *Used;* the layout test checks it against the header.

## Decisions

### D1. Where the member function comes from

- **A (recommended): the pointer the slot object stores, at an offset Sonde checks at run
  time.** When the slot object's function names a member-function type (as
  `shortFunctionName()` already finds), copy the first pointer-sized word after the header
  out with `memcpy`. The layout check (0103, section 3) gains a third queued call, to
  `&QObject::deleteLater` through a pointer, and compares the bytes stored there with the
  bytes of Sonde's own `&QObject::deleteLater`: equal, or nothing is read. Works on every
  ABI whose first word is a code address, MSVC's included, without assuming its form.
- B: keep the class. Nothing private is read, and the gap stays.
- C: record each connection's member-function pointer as it is made. Needs a hook in
  `connect()`, which Qt doesn't offer; 0103 rejected replacing the slot object's function.

*Decided (2026-12-14):* A, as recommended.

### D2. A virtual member function

On Itanium and AArch64, a virtual function's pointer holds a v-table offset, not an
address; on MSVC, the address of a thunk named after no function of the application.

- **A (recommended): say it is virtual, and keep the class:** "a virtual member function
  of Player::Stage". Told apart by the ABI's bit (Itanium: `ptr` odd; AArch64: `adj`
  odd), and on MSVC by a thunk's name. Slots are rarely virtual, and reading the receiver's
  v-table on the delivery thread is a second private layout to trust, with no function
  of known address to check it against.
- B: resolve it through the receiver's v-table: read the receiver's v-table pointer at
  `receiver + adj`, then the entry at the offset. Names the overrider that runs, but
  reads memory chosen by a value Sonde can't check, and differs per ABI.

*Decided (2026-12-14):* A, as recommended.

### D3. A function that can't be named

Where a stack sample's frame has no name (a stripped build on Linux, or no symbols on
Windows), it is `{module, offset}`.

- **A (recommended): keep "a member function of X".** The class says more than a module
  and an offset, and an agent can't look either up without the build.
- B: `{module, offset}`, as a lambda's function is named today when it has no name.
  Consistent, but loses the class.

*Decided (2026-12-14):* A, as recommended.

## Design

- **The layout check** (`metaCallLayoutProblem()`, 0103 section 3) connects, besides its
  method and its lambda, `&QObject::objectNameChanged` to `&QObject::deleteLater`, queued,
  and swallows all three. For the third, it copies `sizeof(void *)` bytes from the slot
  object at `memberOffset` (the header's size rounded up to a pointer's alignment: 16 on a
  64-bit build) and compares them with the first bytes of
  `auto pmf = &QObject::deleteLater` (copied out with `memcpy`). A third result,
  `memberSlotsReadable`, is kept beside `layoutChecked`; a mismatch turns off only the
  member names, not queued deliveries.
- **Reading:** `Detail::readMemberFunction(const void *slotObject)` copies the word (and on
  AArch64 `adj`, the word after it) with `memcpy`, in `signalspy.cpp` beside
  `readMetaCall()`. It is called only for a slot object whose function's name is a
  `QCallableObject<R (C::*)(…)…>`, and only when the check passed.
- **Naming:** a non-virtual address goes through `functionName()`, cached by address as
  today. A name is used as it comes ("Player::Stage::input(QVideoFrame const&)"); a
  `{module, offset}` keeps "a member function of Player::Stage" (D3); a virtual one is "a
  virtual member function of Player::Stage" (D2).
- **The layout test** (`tests/core/test_signalspylayout.cpp`) builds a
  `QCallableObject<decltype(&QObject::deleteLater), List<>, void>` and checks that the
  bytes at `memberOffset` are the pointer's; a test with stream-player's kind of
  connection checks the name a watch records.
- **Docs:** `tools.md`'s "which slots ran?", the changelog (Changed), the rough edge to
  Fixed, and a line in 0103's implementation notes pointing here.

## Implementation notes

All in "Name a queued member-function slot (0113)" (2026-12-14).

- **The check's own receiver:** the pointer is read only from the third call, which goes
  to a receiver of its own. The lambda's slot object stores nothing after its header, so
  reading there would read past it. The check's message now counts "of 3".
- **Only the first word is read on MSVC,** where a pointer to a member of a class with
  single inheritance is one word; the second is read only on ARM, where it says whether
  the function is virtual.
- **Anonymous namespaces:** the pattern that finds the class in the slot object's type
  missed `(anonymous namespace)::Receiver` (and MSVC's `` `anonymous namespace' ``), so
  such a slot was shown as its raw type. It now matches both, and MSVC's calling
  convention (`__cdecl`).
- **Windows is not checked by hand.** The tests that read names run on macOS and Windows;
  the virtual one assumes DbgHelp names MSVC's thunk with "vcall". If CI says otherwise,
  the test says what it is named.
- **Linux is unchanged,** as the design says: the slot object's function has no name
  there, so nothing says it is a member-function pointer.
- **Checked with Sonde:** a `slots` watch and trace on stream-player's
  `s1.video.3.scale` named each delivery
  "Player::Stage::input(Player::Media const&)"; the guide's output was run again.

## References

- `src/core/signaltrace.cpp` (`shortFunctionName()`, `functionName()`,
  `deliverRecorded()`, `metaCallLayoutProblem()`), `src/core/signalspy_p.h`,
  `src/core/signalspy.cpp` (`readMetaCall()`)
- `tests/core/test_signalspylayout.cpp`, `tests/core/test_slots.cpp`
- `docs/guide/tools.md#which-slots-ran-slots`
