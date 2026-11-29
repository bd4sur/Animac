(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
; 说明：本用例为无限心跳；父进程在首次心跳时输出断言与汇总（仅一次）。
(define fk_pass 0)
(define fk_fail 0)
(define fk_done #f)
(define fk_ck
  (lambda (ok name)
    (if ok
        (begin (set! fk_pass (+ fk_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! fk_fail (+ fk_fail 1)) (display "❌ FAIL ") (display name) (newline)))))
(define fk_summary
  (lambda ()
    (display "PASS: ") (display fk_pass) (display "  FAIL: ") (display fk_fail) (newline)))

(define child (System.fork))
(if (== 0 child)
    (begin
      (display "子进程 (即将被exec夺舍)") (newline)
      (System.exec "(native System) (native Math) (import List \"list.scm\") (display \"这是子进程被夺舍后执行的另一段程序\") (newline) (display (* 32 32)) (newline) (display (List.map (List.range 1 5) (lambda (x) (* x x)))) (newline)")
      (display "should not print") (newline))
    (begin
      (fk_ck (> child 0) "fork-child-pid")
      (System.set_interval 500 (lambda ()
        (newline)
        (display "这是亲进程仍在运行的异步回调 Heartbeat @ ") (display (System.timestamp)) (newline)
        (if (not fk_done)
            (begin
              (set! fk_done #t)
              (fk_ck #t "heartbeat-callback-reached")
              (fk_summary)))))))
