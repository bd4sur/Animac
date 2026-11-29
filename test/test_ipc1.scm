(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
; 说明：fork 后父子各有计数器副本，故只在父进程输出断言与汇总。
(define ip1_pass 0)
(define ip1_fail 0)
(define ip1_ck
  (lambda (ok name expected actual)
    (if ok
        (begin (set! ip1_pass (+ ip1_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! ip1_fail (+ ip1_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define ip1_summary
  (lambda ()
    (display "PASS: ") (display ip1_pass) (display "  FAIL: ") (display ip1_fail) (newline)))

(define main
  (lambda ()
    ; 基本创建 / 写 / 读
    (define q (System.make_queue 3))
    (display "queue id=") (display q) (newline)

    (define w1 (System.write q 42 0))
    (display "write immediate=") (display w1) (newline)

    (define r1 (System.read q 0))
    (display "read immediate=") (display r1) (newline)

    ; 空队列超时读取应返回 #undefined
    (define r2 (System.read q 50))
    (display "read timeout empty=") (display r2) (newline)

    ; 满队列超时写入应返回 #f
    (System.write q 1 0)
    (System.write q 2 0)
    (System.write q 3 0)
    (define w4 (System.write q 4 50))
    (display "write timeout full=") (display w4) (newline)

    ; 清空旧队列
    (System.read q 0)
    (System.read q 0)
    (System.read q 0)

    ; 跨进程 FIFO 通信：使用两个单向队列
    ; 期望：child 从 q_to_child 读到 100，parent 从 q_to_parent 读到 200
    (define q_to_child (System.make_queue 1))
    (define q_to_parent (System.make_queue 1))

    (define pid (System.fork))
    (if (== 0 pid)
        (begin
          (define rv (System.read q_to_child 2000))
          (display "child read=") (display rv) (newline)
          (System.write q_to_parent 200 2000))
        (begin
          (System.write q_to_child 100 2000)
          (define rp (System.read q_to_parent 2000))
          (display "parent read=") (display rp) (newline)
          (ip1_ck (== rp 200) "cross-process-parent-read" 200 rp)))

    (display "queue IPC tests done") (newline)
    ;; 父进程侧断言（子进程只打印诊断，不参与计数）
    (if (not (== 0 pid))
        (begin
          (ip1_ck (== w1 #t) "write-immediate" #t w1)
          (ip1_ck (== r1 42) "read-immediate" 42 r1)
          (ip1_ck (== r2 #undefined) "read-timeout-empty" #undefined r2)
          (ip1_ck (== w4 #f) "write-timeout-full" #f w4)
          (ip1_summary)))))

(main)
