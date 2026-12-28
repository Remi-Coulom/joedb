; One arbitrary reader, one tail owner. See concurrency.md.
(set-logic QF_LIA)
(declare-const h Int) ; latest published end
(declare-const d Int) ; highest complete end guaranteed to survive
(declare-const r Int) ; previously sampled end
(declare-const b Int) ; base sampled by current tail owner
(declare-const n Int) ; proposed end
(declare-const i Int) ; arbitrary journal byte offset
(declare-const readers Int) ; number holding shared head lock
(declare-const exclusive Bool)
(declare-const candidate Int) ; header result during exclusive update
(define-fun visible () Int (ite exclusive candidate h))
(define-fun inv ((pub Int) (dur Int) (snap Int)) Bool
 (and (<= 41 snap) (<= snap pub) (<= pub dur)))
(echo "1. initial state")
(push)
(assert (not (inv 41 41 41)))
(check-sat)
(pop)
(assert (inv h d r))
(assert (>= readers 0))
(assert (=> exclusive (= readers 0)))
(echo "2. a protected sample is current and durable")
(push)
(assert (> readers 0))
(assert (not (and (= visible h) (inv h d visible))))
(check-sat)
(pop)
; The only operation that changes h requires the tail. A writer samples
; b = h under the tail and holds it through publication.
(assert (= b h))
(assert (> n b))
(echo "3. a tail write cannot touch any sampled prefix")
(push)
(assert (and (<= 41 i) (< i r) (<= b i) (< i n)))
(check-sat)
(pop)
(echo "4. publish after final sync, reader may still be replaying")
(push)
(assert exclusive)
(assert (not (and (= readers 0) (inv n n r) (< h n))))
(check-sat)
(pop)
(echo "5. crash recovery preserving the durable prefix")
(push)
(declare-const recovered Int)
(assert (>= recovered d))
(assert (not (inv recovered recovered r)))
(check-sat)
(pop)
(echo "6. negative control: a stale writer can damage a snapshot (sat)")
(push)
(declare-const stale Int)
(assert (and (<= 41 stale) (< stale h) (<= stale i) (< i r)))
(check-sat)
(pop)
(echo "7. negative control: former soft-first client at 46c5467e (sat)")
(push)
(assert (and (= h 41) (= d h) (= n 49) (not exclusive) (> readers 0)))
; Reader samples the new soft end n. A crash can leave only d.
(assert (not (inv n d n)))
(check-sat)
(pop)
