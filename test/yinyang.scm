(native System)

;; ---------------------------------------------------------------------------
;; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
;; 说明：Yin-yang puzzle 本身是无限流。这里在打印 "@"/"*" 的 thunk 内计数，
;;       打印满 1024 个字符后核对计数（由模式推导：@=44、*=980）并退出。
;; ---------------------------------------------------------------------------
(define yy_at 0)
(define yy_star 0)
(define yy_total 0)
(define yy_done #f)

(define yy_finish
  (lambda ()
    (set! yy_done #t)
    (newline)
    (if (and (== yy_at 44) (== yy_star 980))
        (begin (display "✅ PASS yinyang-prefix") (newline)
               (display "PASS: 1  FAIL: 0") (newline))
        (begin (display "❌ FAIL yinyang-prefix  expected=@=44,*=980 actual=at")
               (display yy_at) (display ",star") (display yy_star) (newline)
               (display "PASS: 0  FAIL: 1") (newline)))
    (System.exit)))

(define yy_tick
  (lambda (ch)
    (if (not yy_done)
        (begin
          (set! yy_total (+ yy_total 1))
          (if (== ch 0) (set! yy_at (+ yy_at 1)) (set! yy_star (+ yy_star 1)))
          (if (>= yy_total 1024) (yy_finish))))))

;; 安全网：若 2 秒内未完成，判定失败
(System.set_timeout 2000 (lambda ()
  (if (not yy_done)
      (begin (display "❌ FAIL yinyang-timeout") (newline)
             (display "PASS: 0  FAIL: 1") (newline)
             (System.exit)))))

(define Yinyang
(lambda ()
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
(((lambda (x) (begin (display "@") (yy_tick 0) x)) (call/cc (lambda (k) k)))
 ((lambda (x) (begin (display "*") (yy_tick 1) x)) (call/cc (lambda (k) k))))
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
)
)

(define run
  (lambda () {
    (display "测试 Yin-yang Puzzle：")
    (display "期望结果：@*@**@***@****...") (newline)
    (Yinyang)
  })
)

(run)
