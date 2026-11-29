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

(define k #f)
(define count 0)
(define reentered #f)
(dynamic-wind
  (lambda () (set! count (+ count 1)) (display "before\n"))
  (lambda ()
    (call/cc (lambda (c) (set! k c)))
    (display "thunk\n"))
  (lambda () (set! count (+ count 10)) (display "after\n")))

(display "calling k\n")
(if (not reentered)
    (begin
      (set! reentered #t)
      (k #f)))
(display "done\n")
(display "count expected 22, actual ")
(display count)
(newline)
(dw_report (== count 22) "call/cc simple")
(dw_summary)
