(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
; 说明：本用例的“After exit 不应打印”无法在进程内自证，故断言“执行到 exit
;       之前未被提前终止”，summary 在 exit 之前输出；外部 runner 可再校验
;       输出中不出现 “After exit”。
(define ex_pass 0)
(define ex_fail 0)
(define ex_ck
  (lambda (ok name)
    (if ok
        (begin (set! ex_pass (+ ex_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! ex_fail (+ ex_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define ex_summary
  (lambda ()
    (display "PASS: ") (display ex_pass) (display "  FAIL: ") (display ex_fail) (newline)))

(display "Before exit\n")
(ex_ck #t "reached-exit-point")
(ex_summary)
(System.exit)
(display "After exit (should not print)\n")
