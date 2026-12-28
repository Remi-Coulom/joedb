; joedb hard-only checkpoint protocol. See README.md for the abstraction.
; Run with z3 hard_checkpoint.smt2. Each check searches for a counterexample.
(set-logic QF_LIA)
(declare-const h Int) ; selected pair (h,h)
(declare-const a Int) ; last acknowledged end
(declare-const x Int) ; other pair
(declare-const y Int)
(declare-const n Int) ; proposed transaction end
(declare-const u Int) ; possible first copy after crash
(declare-const v Int) ; possible second copy after crash
(declare-const complete Bool) ; correct prefix through n, including length
(define-fun winner ((p Int) (q Int) (r Int)) Int
  (ite (and (= q r) (> q p)) q p))
(define-fun valid ((p Int) (q Int) (r Int) (ack Int)) Bool
  (and (>= ack 41) (>= p ack) (>= q 0) (>= r 0) (= (winner p q r) p)))
(define-fun ready ((p Int) (q Int) (r Int) (ack Int)) Bool
  (and (valid p q r ack) (<= r p)))
; After selection, swap the two pairs if the new one won.
(define-fun safe ((i Int) (j Int)) Bool
  (let ((w (winner h i j)))
    (or (and (= w h) (valid h i j a))
        (and (= w n) complete (valid n h h a)))))

(echo "1. initialized journal")
(push)
(assert (not (ready 41 41 41 41)))
(check-sat)
(pop)

(assert (valid h x y a))
(assert (> n h))
(assert (>= u 0))
(assert (>= v 0))

(echo "2. crash during first clear, including its sync")
(push)
(assert (< x y))
(assert (<= u x))
(assert (not (valid h u y a)))
(check-sat)
(pop)

; If x < y, the first clear is now durable. Otherwise x > y.
(define-fun f () Int (ite (< x y) 0 x))
(echo "3. crash during second clear, including its sync")
(push)
(assert (distinct x y))
(assert (<= v y))
(assert (not (valid h f v a)))
(check-sat)
(pop)

(echo "4. completed repair or equal pair skipped")
(push)
(assert (not (ite (= x y) (ready h x y a) (ready h f 0 a))))
(check-sat)
(pop)

(echo "5. crash during data writes, first copy or barrier")
(push)
(assert (ready h x y a))
(assert (not (safe u y)))
(check-sat)
(pop)

(echo "6. crash during second copy or final sync")
(push)
(assert (ready h x y a))
; Either the second copy is unchanged or the barrier predecessors persisted.
(assert (or (= v y) (and (= u n) complete)))
(assert (not (safe u v)))
(check-sat)
(pop)

(echo "7. successful final sync, swap pairs and acknowledge")
(push)
(assert (and (= u n) (= v n) complete))
(assert (not (and (safe u v) (ready n h h n))))
(check-sat)
(pop)

(echo "8. negative control: skip repair (expect sat)")
(push)
(assert (and (= h 384) (= a h) (= x 1023) (= y 768)
             (= n y) (= u n) (not complete)))
(assert (not (safe u y)))
(check-sat)
(pop)
