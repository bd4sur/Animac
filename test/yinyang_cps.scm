(native System)

;; ---------------------------------------------------------------------------
;; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
;; 说明：CPS 版 Yin-yang 是无限流。在打印 "@"/"*" 的 thunk 内计数，
;;       打印满 1022 个字符后核对计数（@=44、*=978）并退出。
;;       注：CPS 版每个字符占用 1 个调用栈帧，而进程帧栈上限为 1024 帧
;;       （doc/manual.md §3.6），1024 个字符会正好触顶报错，故取 1022。
;; ---------------------------------------------------------------------------
(define yc_at 0)
(define yc_star 0)
(define yc_total 0)
(define yc_done #f)

(define yc_finish
  (lambda ()
    (set! yc_done #t)
    (newline)
    (if (and (== yc_at 44) (== yc_star 978))
        (begin (display "✅ PASS yinyang-cps-prefix") (newline)
               (display "PASS: 1  FAIL: 0") (newline))
        (begin (display "❌ FAIL yinyang-cps-prefix  expected=@=44,*=978 actual=at")
               (display yc_at) (display ",star") (display yc_star) (newline)
               (display "PASS: 0  FAIL: 1") (newline)))
    (System.exit)))

(define yc_tick
  (lambda (ch)
    (if (not yc_done)
        (begin
          (set! yc_total (+ yc_total 1))
          (if (== ch 0) (set! yc_at (+ yc_at 1)) (set! yc_star (+ yc_star 1)))
          (if (>= yc_total 1022) (yc_finish))))))

;; 安全网
(System.set_timeout 2000 (lambda ()
  (if (not yc_done)
      (begin (display "❌ FAIL yinyang-cps-timeout") (newline)
             (display "PASS: 0  FAIL: 1") (newline)
             (System.exit)))))

;; Yin-yang puzzle
;(((lambda (x) (display "@") x) (call/cc (lambda (k) k)))
; ((lambda (x) (display "*") x) (call/cc (lambda (k) k))))

;; Continuation-passing style Yin-yang puzzle
(
(lambda (cont)
  ((lambda (cont)
     ((lambda (cont)
        (cont (lambda (x)
                (lambda (k)
                  ((lambda (cont) (begin (display "@") (yc_tick 0) (cont x)))
                   (lambda (m) (k m)))))))
      (lambda (m-res)
        ((lambda (k) (cont k))
         (lambda (n-res)
           ((m-res n-res)
            (lambda (a) (cont a))))))))
   (lambda (m-res)
        ((lambda (cont)
           ((lambda (cont)
              (cont (lambda (x)
                      (lambda (k)
                        ((lambda (cont) (begin (display "*") (yc_tick 1) (cont x)))
                         (lambda (m) (k m)))))))
            (lambda (m-res)
              ((lambda (k) (cont k))
               (lambda (n-res)
                 ((m-res n-res)
                  (lambda (a) (cont a))))))))
         (lambda (n-res)
              ((m-res n-res)
               (lambda (a) (cont a))))))))
(lambda (x) x))
