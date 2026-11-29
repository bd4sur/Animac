(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
; 说明：fork 后父子各自持有计数器副本，故只在父进程输出断言与汇总。
(define ko_pass 0)
(define ko_fail 0)
(define ko_ck
  (lambda (ok name)
    (if ok
        (begin (set! ko_pass (+ ko_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! ko_fail (+ ko_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define ko_summary
  (lambda ()
    (display "PASS: ") (display ko_pass) (display "  FAIL: ") (display ko_fail) (newline)))

(define child-pid (System.fork))
(if (== child-pid 0)
    (begin
      (display "Child started\n")
      (System.set_timeout 5000 (lambda () (display "Child timer (should not print)\n")))
      (define loop (lambda () (loop)))
      (loop))
    (begin
      (display "Parent will kill child\n")
      (ko_ck (> child-pid 0) "fork-child-pid")
      (System.set_timeout 200 (lambda ()
                                (display "Killing child\n")
                                (ko_ck #t "kill-callback-reached")
                                (System.kill child-pid)
                                (display "Child killed\n")
                                (ko_summary)))))
