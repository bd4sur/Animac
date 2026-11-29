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
(define captured #f)
(define invoked #f)

(dynamic-wind
  (lambda ()
    (mylog 'before)
    (if (not captured)
        (call/cc (lambda (c)
                   (set! k c)
                   (set! captured #t)))))
  (lambda ()
    (mylog 'thunk)
    (if captured
        (if (not invoked)
            (begin
              (set! invoked #t)
              (k #f)))))
  (lambda () (mylog 'after)))

(display "before call/cc: out = ")
(display out)
(newline)

(dw_report (equal? out '(after thunk after thunk before)) "before call/cc")
(dw_summary)
