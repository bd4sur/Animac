;; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define dw_pass 0)
(define dw_fail 0)
(define dw_report
  (lambda (ok name)
    (if ok
        (begin (set! dw_pass (+ dw_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! dw_fail (+ dw_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define dw_summary
  (lambda ()
    (display "PASS: ") (display dw_pass) (display "  FAIL: ") (display dw_fail) (newline)))

(define x 0)
(dynamic-wind
  (lambda () (set! x (+ x 1)))
  (lambda () (set! x (+ x 10)))
  (lambda () (set! x (+ x 100))))
(display "basic: x expected 111, actual ")
(display x)
(newline)
(dw_report (== x 111) "basic")
(dw_summary)
