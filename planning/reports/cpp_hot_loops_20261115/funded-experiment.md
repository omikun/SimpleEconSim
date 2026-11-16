# Discarded forecast-column integration

A second prototype packed buyer quantities, price limits, budgets and identity
references into immutable parallel byte arrays, then scanned them in C++ with
the GIL released. Five direct contract tests and the 32-turn state/event parity
comparisons passed. The full run averaged .997482 seconds versus 1.022886 for
the preceding account slice, but that does not establish a forecast speedup.

The extra turn-33 profile showed 123 native queries required 120 fresh frames.
The whole `funded_sales` path grew from .093 to .097 profiled seconds, with
household basket preparation dominating both. Most callers open a new wallet
observation window; the frame cannot safely reuse an older cash snapshot.
Thus packing did not amortize and the additional integration was removed.

The preserved timing and parity files document the experiment; none of its
production integration, native APIs or extra compatibility tests remain in
the shipped code. A useful later conversion would batch the underlying basket
preparation or move an entire decision phase, rather than merely moving its
last short reduction into native code.
