
(define filter
  (lambda (f lst)
    (if (null? lst)
        '()
        (if (f (car lst))
            (cons (car lst) (filter f (cdr lst)))
            (filter f (cdr lst))))))

(define concat
  (lambda (a b)
    (if (null? a)
        b
        (cons (car a) (concat (cdr a) b)))))

(define partition
  (lambda (op pivot array)
    (filter (lambda (x) (if (op x pivot) #t #f)) array)))

(define quicksort
  (lambda (array)
    (define pivot #f)
    (if (or (null? array) (null? (cdr array)))
        array
        {
          (set! pivot (car array))
          (concat (quicksort (partition < pivot array))
                  (concat (partition == pivot array)
                          (quicksort (partition > pivot array))))
        }
    )
))

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define qs_pass 0)
(define qs_fail 0)
(define qs_check
  (lambda (ok name expected actual)
    (if ok
        (begin (set! qs_pass (+ qs_pass 1)) (display "✅ PASS ") (display name) (newline))
        (begin (set! qs_fail (+ qs_fail 1))
               (display "❌ FAIL ") (display name)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define qs_summary
  (lambda ()
    (display "PASS: ") (display qs_pass) (display "  FAIL: ") (display qs_fail) (newline)))

(define run
  (lambda () {
    (display "快速排序：测试验证列表操作、if、and/or等特殊结构")(newline)
    (display "期望结果：(-3 -3 -2 -1 0 1 2 3 4 5 5 6 6 6 7 8 9)")(newline)
    (define qs_out (quicksort '(6 -3 5 9 -2 6 1 7 -3 5 3 0 4 -1 6 8 2)))
    (display "实际结果：") (display qs_out)
    (newline)
    (newline)
    (qs_check (equal? qs_out '(-3 -3 -2 -1 0 1 2 3 4 5 5 6 6 6 7 8 9))
              "quicksort-sample" '(-3 -3 -2 -1 0 1 2 3 4 5 5 6 6 6 7 8 9) qs_out)
    (qs_summary)
  })
)
