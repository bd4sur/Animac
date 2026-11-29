(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define ks_pass 0)
(define ks_fail 0)
(define ks_ck
  (lambda (ok name)
    (if ok
        (begin (set! ks_pass (+ ks_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! ks_fail (+ ks_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define ks_summary
  (lambda ()
    (display "PASS: ") (display ks_pass) (display "  FAIL: ") (display ks_fail) (newline)))

(display "Before kill\n")
(ks_ck #t "reached-kill-point")
(ks_summary)
(System.kill 0)
(display "After kill (should not print)\n")
