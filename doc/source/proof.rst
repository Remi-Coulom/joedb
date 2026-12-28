Correctness Proofs
==================

.. note:: This document was produced by GPT-6.3 Astra Light.

This page proves crash safety for :doc:`checkpoints` in hard mode and then
extends the result to :doc:`concurrency`. The proof models joedb commit ``1c7eb806``, specifically
``Readonly_Journal::read_checkpoint``, the writable constructor, and
``Writable_Journal::hard_checkpoint_at``. It covers a single serialized writer
using only hard checkpoints in an already initialized journal.

**Theorem.** After any finite sequence of commits, crashes, and restarts,
the selected journal consists of whole transactions and contains every
transaction whose hard checkpoint returned successfully. A crash during a
commit may include or exclude that entire transaction. Once recovery selects
it, subsequent recovery cannot lose it. A transaction here means the whole
batch since the preceding selected checkpoint.

The conclusion concerns the selected prefix. The physical file may contain
an arbitrary extra tail. Normal writable opening can refuse such a file.
Use ``Recovery::overwrite`` to resume at the selected end. Refusal before
repair leaves the disk unchanged.

Storage assumptions
-------------------

* The initial signature, version, 41-byte header and both pairs (41,41)
  are durable. Positions fit in a nonnegative signed 64-bit word.
* The writer appends a correct encoded transaction starting at the selected
  end H and ending at N > H, possibly replacing an abandoned tail. No write
  damages bytes outside its range or shrinks the file below H. In particular,
  the committed prefix and the other checkpoint pair survive.
* A torn checkpoint word contains old or intended bits in any combination.
  Synchronized writes do not later revert. A successful ordering barrier
  ensures that if any effect of the second copy survives, the entire first
  copy and the transaction through N, including the necessary file length,
  survive. The barrier itself need not make anything durable on return.
* A successful final data sync makes both copies, data, and necessary length
  durable. Each successful repair sync makes its clear durable. A crash
  during a sync can occur before these guarantees take effect.
* After a system crash, restart observes the persistent image and no old
  pending writes can arrive later. The writer runs the constructor before
  reuse. Operations succeed or execution crashes. Continuing after I/O errors,
  process-only failures with surviving dirty caches, concurrent access,
  creation, soft checkpoints and ``ignore_header`` are outside the theorem.

No prefix persistence assumption is needed for unsynchronized appends.

Crash safety
------------

At a recovery boundary, call the highest matching pair (H,H) and the other
pair (X,Y), in physical write order. Ties are harmless. Let A be the end
of the last acknowledged transaction.

**Invariant I.** H >= A >= 41, the journal through H is a durable sequence
of whole transactions extending all acknowledgments, and X = Y implies
Y <= H. All four words are nonnegative.

**Ready invariant.** I holds and Y <= H, even when X and Y differ.
That last inequality prevents a first-copy write from publishing a higher
checkpoint before the data barrier. Both invariants hold initially.

Recovery establishes the ready invariant
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Equal copies already satisfy the ready invariant. For unequal copies the constructor clears
the first copy if X < Y and synchronizes it before clearing the second.
Clearing a nonnegative word can only remove set bits, so a partially cleared
first copy U satisfies 0 <= U <= X < Y. No new match is possible.

During the second clear there are two cases.

* If X < Y, the first copy is durably zero. Equality can occur only at zero.
* If X > Y, the untouched first copy exceeds every possible partially cleared
  second copy V because V <= Y < X.

Thus every interrupted repair preserves I with exactly the same H and data.
After the final sync the second copy is zero, establishing the ready invariant. This argument
applies again after any number of interrupted repairs.

Commit preserves the invariants
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

1. While writing the tail, first copy, or barrier, the second copy remains
   Y <= H. Even if the first copy becomes an arbitrary nonnegative value,
   a match cannot beat H. The old prefix survives.
2. While writing the second copy or waiting for the final sync, an unchanged
   second copy gives the same result. If it changed, the barrier guarantees
   first copy N and a correct durable prefix through N. The only possible
   new match is N. Selection therefore returns H or the complete N.
3. After successful sync the pair is (N,N). Relabel it as selected, with
   (H,H) now inactive. Since H < N, the ready invariant holds with A advanced to N. A crash
   between sync and acknowledgment also satisfies I with the old A.

These cases are closed under composition. Every surviving prefix extends
the preceding one because no transition modifies journal data below H.
This proves the theorem by induction without bounding the number of crashes.

Concurrent snapshots and hard commits
-------------------------------------

Consider two operations on the same local journal.

* A writer acquires exclusive ownership of the tail, refreshes the checkpoint
  and its application state, computes a transaction, and **only** publishes
  a hard checkpoint before releasing the tail.
* A reader samples the checkpoint under the shared head lock, then replays
  through that fixed end into private state. A read includes the refresh.
  A later query on a cached database can of course return an older snapshot.

**Claim.** With the assumptions below, completed operations admit a serial
order respecting real time. Each read returns exactly the prefix at its
place in that order. Every prefix returned before a system crash is a prefix
of the recovered journal.

Scope and implementation
~~~~~~~~~~~~~~~~~~~~~~~~

Assume the storage guarantees above, including restart through
the constructor after a system crash. Each participant has its own journal,
file handle with independent lock ownership, and replay state. The file is
neither replaced nor truncated. All participants honor the locks, and writes
are coherent with reads after lock handoff. No process dies independently
while others continue, and no operation throws. Replay consumes complete
records through its bound and discards any speculative read-ahead before
refreshing. A reader exposes its result only after replay finishes.

* In ``src/joedb/journal/Abstract_File.h`` the head and tail locks use distinct
  byte ranges. Actual exclusion depends on the backend. In particular,
  ``Posix_File.cpp`` warns about same-process opens with classic POSIX locks.
* For shared writes, ``Tail_Exclusive_Lock`` calls ``Writable_Journal::lock_pull``,
  which acquires the tail before reading the header. This read needs no
  head lock because every header modifier must already own the tail. The
  caller must advance to the refreshed end before appending. Calling
  ``hard_checkpoint_at`` alone does not enforce this contract.
* ``Readonly_Journal::pull`` uses a shared head lock. Construction uses
  ``Journal_Construction_Lock``. The hard writer takes the exclusive head
  lock after flushing the tail and holds it through both checkpoint writes,
  the barrier and the final data sync. Constructor repair also excludes
  header readers and leaves the selected end unchanged.
* ``play_until_checkpoint`` passes the selected end by value to ``play_until``,
  which flushes the file buffer after replay. The claim excludes arbitrary
  raw reads, user callbacks sharing half-replayed state, and remote effects.

Proof by induction over lock and publication events
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Let H denote the last published end, D the largest complete prefix guaranteed
durable, and R an arbitrary reader's sampled end. The invariant is
``41 <= R <= H <= D``. In addition, every byte in [41,R) retains the
value sampled by this reader. Initially all ends are 41. The same proof
starts at a recovered hard end. H is the abstract published value, even
while an exclusive owner is modifying the physical header.

1. Only a tail owner may publish. After it refreshes at B = H, no other
   writer can change H before it publishes or releases the tail. Lock
   acquisition, release and reader actions preserve this equality. Hence
   its transaction uses the preceding committed state. Its writes start
   at B or later and cannot intersect [41,R). Header writes are below 41.
2. A reader holding the shared head lock excludes every header change.
   Its sample therefore returns H, even if a writer has flushed a partial
   tail. Set R to H. Subsequent writers preserve this reader's bytes by
   step 1, even after it releases the head lock. The snapshot operation
   linearizes at the protected sample.
3. After successful final sync, while the head is still exclusively held,
   linearize the commit by setting H and D to N > B. No reader can sample
   the intermediate header. Each earlier R remains valid and the new
   prefix extends the old one. A no-op commit leaves the state unchanged.
4. A system crash before publication may recover H or a complete pending
   transaction, by the hard-checkpoint proof. Include that pending write
   in the serial history exactly when recovered. After publication the
   new prefix must survive. In either case no completed read is undone.

The reader was arbitrary, so the argument holds for any number of readers.
Each linearization point is within its operation, which preserves real-time
order. Transactions that read current state under the tail lock and make
one publication are therefore strictly serializable in this model. This
safety result makes no fairness or progress claim.

Application to local client transactions
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

In ``src/joedb/concurrency/Writable_Client.h``, ``transaction()`` holds the tail
lock across refresh, the callback and ``do_checkpoint()``. With
``set_hard_checkpoint(true)``, the latter appends any configured markers and
calls ``hard_checkpoint()`` directly. Only the soft-mode branch calls
``soft_checkpoint()``.

For a local transaction with no other publication, a reader sampling before
the writer takes the head lock sees H. A reader arriving during the header
update must wait until the final sync and lock release. It then sees N or a
later durable end. This establishes step 3 for the client path. The argument
requires all writers to use hard mode throughout, with no intermediate
checkpoints in callbacks or soft publications from connection pulls.

The regression test ``Client.hard_transaction_never_publishes_soft_checkpoint``
opens a read-only view at each head unlock and compares the visible and
hard ends. Checking only the final header would miss a transient publication.

Negative control from the previous implementation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

At commit ``46c5467e``, hard mode called ``soft_checkpoint()`` and then
``hard_checkpoint()`` under separate head locks. Consider an already durable
empty journal.

1. A writer holds the tail and publishes a complete soft transaction ending
   at 49. The soft call releases the head lock. No new bytes need be durable.
2. An independent read-only journal acquires the shared head lock, sees 49,
   replays the transaction and returns. It does not need the tail lock.
3. Power fails before the hard call. The persistent image can still be the
   original empty journal ending at 41.

The former sequence allowed R = 49 while D = 41, violating the invariant
even with atomic writes and prefix persistence. Direct hard publication
removes that intermediate unlock. The example still explains why the
durability claim excludes soft mode.

Checking the proof with Z3
--------------------------

The induction and the correspondence with C++ are manual. Z3 checks the
arithmetic and logical implications below. The model assumes the storage
contract and lock semantics. It does not execute C++ or enumerate thread
interleavings.

Run these commands from the joedb repository root with Z3 (tested with
version 4.13.3).

.. code-block:: sh

   z3 doc/source/proof/tearing.smt2
   z3 doc/source/proof/hard_checkpoint.smt2
   z3 doc/source/proof/concurrency.smt2

Each check asks whether a counterexample exists. An answer of ``unsat``
rules one out under the stated assumptions. The negative controls
deliberately weaken the protocol and should yield ``sat``.

Torn checkpoint words
~~~~~~~~~~~~~~~~~~~~~

Each bit of a torn word may come from either the old or the intended
value. The single check returns ``unsat``. The sign bit stays clear,
and an interrupted write of zero cannot increase the old value.

.. literalinclude:: proof/tearing.smt2
   :language: scheme

Recovery and commit
~~~~~~~~~~~~~~~~~~~

The first seven checks return ``unsat``. The Boolean ``complete`` means
that both the data through N and the necessary file length are durable.

The last check returns ``sat``. Suppose H = 384 and an update of (256,256)
to (1023,1023) leaves (1023,768) because only the second least significant
byte of the second copy changed. Without repair, the next transaction
ending at 768 can produce (768,768) before its data is durable.

.. literalinclude:: proof/hard_checkpoint.smt2
   :language: scheme

Concurrent access
~~~~~~~~~~~~~~~~~

The first five checks return ``unsat``. They assume mutual exclusion,
B = H while the writer owns the tail before publication, and the crash
safety result above. The last two return ``sat`` for a writer acting on a
stale checkpoint and for the previous client's premature soft publication.

.. literalinclude:: proof/concurrency.smt2
   :language: scheme
