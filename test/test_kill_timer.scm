(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define kt_pass 0)
(define kt_fail 0)
(define kt_ck
  (lambda (ok name)
    (if ok
        (begin (set! kt_pass (+ kt_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! kt_fail (+ kt_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define kt_summary
  (lambda ()
    (display "PASS: ") (display kt_pass) (display "  FAIL: ") (display kt_fail) (newline)))

(define kt_timer (System.set_timeout 100 (lambda () (display "Timer fired (should not print)\n"))))
(kt_ck (not (undefined? kt_timer)) "timer-registered")
(display "Before kill\n")
(kt_ck #t "reached-kill-point")
(kt_summary)
(System.kill 0)
(display "After kill (should not print)\n")
