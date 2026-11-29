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

(define out '())
(define mylog (lambda (x) (set! out (cons x out))))

(dynamic-wind
  (lambda () (mylog 'outer-before))
  (lambda ()
    (dynamic-wind
      (lambda () (mylog 'inner-before))
      (lambda () (mylog 'thunk))
      (lambda () (mylog 'inner-after)))
    (mylog 'between)
    (dynamic-wind
      (lambda () (mylog 'inner2-before))
      (lambda () (mylog 'thunk2))
      (lambda () (mylog 'inner2-after))))
  (lambda () (mylog 'outer-after)))

(display "nested: out = ")
(display out)
(newline)

(define expected '(outer-after inner2-after thunk2 inner2-before between inner-after thunk inner-before outer-before))
(dw_report (equal? out expected) "nested")
(dw_summary)
