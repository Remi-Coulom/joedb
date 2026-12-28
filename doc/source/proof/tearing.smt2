; Nonnegative signed 64-bit inputs. Each bit can independently come from
; the old word or the intended replacement. A set mask bit keeps the old bit.
(set-logic QF_BV)
(declare-const old (_ BitVec 64))
(declare-const new (_ BitVec 64))
(declare-const mask (_ BitVec 64))
(define-fun zero () (_ BitVec 64) (_ bv0 64))
(define-fun torn () (_ BitVec 64)
  (bvor (bvand old mask) (bvand new (bvnot mask))))
(assert (bvsge old zero))
(assert (bvsge new zero))
(assert (or (bvslt torn zero) (and (= new zero) (bvsgt torn old))))
(check-sat)
