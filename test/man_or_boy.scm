
(define A
  (lambda (k x1 x2 x3 x4 x5)
      (define B
        (lambda ()
            (set! k (- k 1))
            (A k B x1 x2 x3 x4)))
      (if (<= k 0)
          (+ (x4) (x5))
          (B))))

(define thunk_1  (lambda () 1))
(define thunk_m1 (lambda () -1))
(define thunk_0  (lambda () 0))

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define mob_pass 0)
(define mob_fail 0)
(define mob_check
  (lambda (ok name expected actual)
    (if ok
        (begin (set! mob_pass (+ mob_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! mob_fail (+ mob_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define mob_summary
  (lambda ()
    (display "PASS: ") (display mob_pass) (display "  FAIL: ") (display mob_fail) (newline)))

(define run
  (lambda () {
    (display "Man or Boy Test")(newline)
    (define a10 (A 10 thunk_1 thunk_m1 thunk_m1 thunk_1 thunk_0))
    (define a11 (A 11 thunk_1 thunk_m1 thunk_m1 thunk_1 thunk_0))
    (define a12 (A 12 thunk_1 thunk_m1 thunk_m1 thunk_1 thunk_0))
    (display "A[10] = ") (display a10) (display " / 期望-67") (newline)
    (display "A[11] = ") (display a11) (display " / 期望-138") (newline)
    (display "A[12] = ") (display a12) (display " / 期望-291") (newline)
    (newline)
    (mob_check (== a10 -67) "man-or-boy-A10" -67 a10)
    (mob_check (== a11 -138) "man-or-boy-A11" -138 a11)
    (mob_check (== a12 -291) "man-or-boy-A12" -291 a12)
    (mob_summary)
  })
)
