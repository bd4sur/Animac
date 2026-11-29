(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define exa_pass 0)
(define exa_fail 0)
(define exa_ck
  (lambda (ok name)
    (if ok
        (begin (set! exa_pass (+ exa_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! exa_fail (+ exa_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define exa_summary
  (lambda ()
    (display "PASS: ") (display exa_pass) (display "  FAIL: ") (display exa_fail) (newline)))

(define exa_timer (System.set_timeout 100 (lambda () (display "Timer fired after exit\n"))))
(exa_ck (not (undefined? exa_timer)) "timer-registered")
(display "Before exit\n")
(exa_ck #t "reached-exit-point")
(exa_summary)
(System.exit)
(display "After exit (should not print)\n")
