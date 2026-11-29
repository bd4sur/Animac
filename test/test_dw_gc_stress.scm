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

(native System)

(define out '())
(define mylog (lambda (x) (set! out (cons x out))))
(define k #f)
(define invoked #f)

(dynamic-wind
  (lambda ()
    (mylog 'outer-before)
    (System.gc))
  (lambda ()
    (dynamic-wind
      (lambda ()
        (mylog 'inner-before)
        (System.gc))
      (lambda ()
        (call/cc (lambda (c) (set! k c)))
        (mylog 'thunk))
      (lambda ()
        (mylog 'inner-after)
        (System.gc))))
  (lambda ()
    (mylog 'outer-after)
    (System.gc)))

(if (not invoked)
    (begin
      (set! invoked #t)
      (k #f)))

(display "gc stress: out = ")
(display out)
(newline)

(dw_report (equal? out '(outer-after inner-after thunk inner-before outer-before
                         outer-after inner-after thunk inner-before outer-before))
           "gc stress")
(dw_summary)
