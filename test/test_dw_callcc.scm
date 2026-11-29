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
(define out '())
(define invoked #f)
(dynamic-wind
  (lambda () (set! out (cons 'before out)))
  (lambda ()
    (call/cc (lambda (c) (set! k c)))
    (set! out (cons 'thunk out)))
  (lambda () (set! out (cons 'after out))))

(if (not invoked)
    (begin
      (set! invoked #t)
      (k #f)))

(display "call/cc: out = ")
(display out)
(newline)


(dw_report (equal? out '(after thunk before after thunk before)) "call/cc")
(dw_summary)
