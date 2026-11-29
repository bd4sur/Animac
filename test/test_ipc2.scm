(native System)

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
; 说明：fork 后父子各有计数器副本，故断言与汇总只在父进程输出；
;       子进程把读到的值回送到 done 队列，由父进程统一核对。
(define ip2_pass 0)
(define ip2_fail 0)
(define ip2_ck
  (lambda (ok name expected actual)
    (if ok
        (begin (set! ip2_pass (+ ip2_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! ip2_fail (+ ip2_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define ip2_summary
  (lambda ()
    (display "PASS: ") (display ip2_pass) (display "  FAIL: ") (display ip2_fail) (newline)))

(define main
  (lambda ()
    ; 多消费者测试：容量为 2 的队列，两个子进程读取，父进程写入两个值
    (define q (System.make_queue 2))
    (define done (System.make_queue 2))

    (define pid1 (System.fork))
    (if (== 0 pid1)
        (begin
          (define v1 (System.read q 1000))
          (display "consumer1 read=") (display v1) (newline)
          (System.write done v1 1000))
        (begin
          (define pid2 (System.fork))
          (if (== 0 pid2)
              (begin
                (define v2 (System.read q 1000))
                (display "consumer2 read=") (display v2) (newline)
                (System.write done v2 1000))
              (begin
                (define w1 (System.write q 111 100))
                (define w2 (System.write q 222 100))
                (define ra (System.read done 1000))
                (define rb (System.read done 1000))
                (ip2_ck (== w1 #t) "parent-write-1" #t w1)
                (ip2_ck (== w2 #t) "parent-write-2" #t w2)
                (ip2_ck (or (and (== ra 111) (== rb 222))
                            (and (== ra 222) (== rb 111)))
                        "consumers-got-both-values" '(111 222) (cons ra (cons rb '())))
                (ip2_summary)))))

    (display "mpmc test done") (newline)))

(main)
