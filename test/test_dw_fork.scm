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
(define pid #f)

(dynamic-wind
  (lambda () (mylog 'before))
  (lambda ()
    (mylog 'thunk-start)
    (set! pid (System.fork))
    (if (== 0 pid)
        (System.exit)
        (mylog 'forked))
    (mylog 'thunk-end))
  (lambda () (mylog 'after)))

(display "fork: out = ")
(display out)
(newline)

(dw_report (equal? out '(after thunk-end forked thunk-start before)) "fork")
(dw_summary)
