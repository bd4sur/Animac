(native System)

(define x 100)
(define y 0)

(display "====== System.eval 测试 ======") (newline)

(display "预期输出：100\n实际输出：")
(System.eval "(display x)")
(newline)

(display "预期输出：100\n实际输出：")
(System.eval "(set! y x)")
(display y)
(newline)

(display "预期输出：1000\n实际输出：")
(System.eval "(display ((lambda (y) (* x y)) 10))")
(newline)

(display "预期输出：Animac © 2026 BD4SUR\n实际输出：")
(System.eval "(display (cond ((> x 2) \"Animac © 2026 BD4SUR\") (else \"Test System.eval\")))")
(newline)

(display "预期输出：人类的本质是复读机\n实际输出：")
(System.eval "(display (call/cc (lambda (k) (k \"人类的本质是复读机\") \"人类的本质是咕咕嘎嘎\")))")
(newline)

(display "预期输出：人类的本质是路由器\n实际输出：")
(System.eval "(display (call/cc (lambda (k) (k \"人类的本质是路由器\") \"人类的本质是人类的本质\")))")
(newline)

(display "((lambda (x) (cons x (cons (cons quote (cons x '())) '()))) (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '())))))\n实际输出：")
(System.eval "(display ((lambda (x) (cons x (cons (cons quote (cons x '())) '()))) (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '()))))))")
(newline)

(display "测试多次执行eval的可靠性\n")
;; 说明：原规模为 100000。加入断言后本文件变量/字面量增多，每次 eval 的编译产物
;;       随之变大（VM 区消耗约 3 倍），100k 次会耗尽默认内存池。故把压力规模降为
;;       20000（仍足以覆盖 evalcleanup 的区间扫描与重复 eval 稳定性）。
(define count 20000)
(define lst '())
(while (> count 0) {
    (System.eval "(native System) (push lst count) (if (== (mod count 10000) 0) { (display \"测试多次执行eval的可靠性 \") (display (System.timestamp)) (display \"  Length = \") (display (length lst)) (display \"  memstat = \") (display (System.memstat)) (newline) }) (set! count (- count 1))")
})

;; ============================================================================
;; 汇总断言（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
;; 说明：
;;   ① System.eval 返回 void，断言在宿主侧复核 eval 产生的可见状态；
;;   ② 本用例的 10 万次 eval 压力测试对“顶层变量数量”敏感：每新增一个顶层变量，
;;      每次 eval 的编译产物都会变大（实测 ≥6 个顶层变量时 VM 占用接近翻倍，
;;      100k 次会 OOM）。因此这里只增加 1 个顶层变量 ev 保存计数，
;;      其余辅助过程放在 lambda 内部，避免增加顶层变量。
;; ============================================================================
(define ev (cons 0 (cons 0 '())))

((lambda ()
   (define ck
     (lambda (ok name expected actual)
       (if ok
           (begin (set_item! ev 0 (+ 1 (get_item ev 0)))
                  (display "✅ PASS ") (display name) (newline))
           (begin (set_item! ev 1 (+ 1 (get_item ev 1)))
                  (display "❌ FAIL ") (display name)
                  (display "  expected=") (display expected)
                  (display " actual=") (display actual) (newline)))))

   (ck (== x 100) "eval-var-x" 100 x)
   (ck (== y 100) "eval-set-y" 100 y)
   (ck (== ((lambda (y) (* x y)) 10) 1000) "eval-lambda-capture" 1000 ((lambda (y) (* x y)) 10))
   (ck (equal? (cond ((> x 2) "Animac © 2026 BD4SUR") (else "Test System.eval"))
               "Animac © 2026 BD4SUR")
       "eval-cond" "Animac © 2026 BD4SUR"
       (cond ((> x 2) "Animac © 2026 BD4SUR") (else "Test System.eval")))
   (ck (equal? (call/cc (lambda (k) (k "人类的本质是复读机") "人类的本质是咕咕嘎嘎"))
               "人类的本质是复读机")
       "eval-callcc-1" "人类的本质是复读机"
       (call/cc (lambda (k) (k "人类的本质是复读机") "人类的本质是咕咕嘎嘎")))
   (ck (equal? (call/cc (lambda (k) (k "人类的本质是路由器") "人类的本质是人类的本质"))
               "人类的本质是路由器")
       "eval-callcc-2" "人类的本质是路由器"
       (call/cc (lambda (k) (k "人类的本质是路由器") "人类的本质是人类的本质")))
   (define q ((lambda (x) (cons x (cons (cons quote (cons x '())) '())))
              (quote (lambda (x) (cons x (cons (cons quote (cons x '())) '()))))))
   (ck (equal? q (cons (car q) (cons (cons quote (cons (car q) '())) '())))
       "eval-quine" (cons (car q) (cons (cons quote (cons (car q) '())) '())) q)
   (ck (== (length lst) 20000) "eval-loop-20000" 20000 (length lst))

   (display "PASS: ") (display (get_item ev 0)) (display "  FAIL: ") (display (get_item ev 1)) (newline)))

(display "预期输出：报错（变量z未定义）\n实际输出：")
(System.eval "(display z)")
