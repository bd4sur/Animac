;; 解数独：用于测试语言核心、call/cc和列表原位操作
;; 2025-06-30

(import List "list.scm")

(define board '(
  (1 2 3 0 0 0 0 0 0)
  (4 5 6 0 0 0 0 0 0)
  (7 8 9 0 0 0 0 0 0)
  (0 0 0 1 2 3 0 0 0)
  (0 0 0 4 5 6 0 0 0)
  (0 0 0 7 8 9 0 0 0)
  (0 0 0 0 0 0 1 2 3)
  (0 0 0 0 0 0 4 5 6)
  (0 0 0 0 0 0 7 8 9)
))

(define RANK 9)

(define get_cell (lambda (board i j) (get_item (get_item board i) j)))
(define set_cell (lambda (board i j n) (set_item! (get_item board i) j n)))

(define show
  (lambda (board)
    (define i 0)
    (while (< i RANK) {
        (display "\t")
        (display (get_item board i))
        (newline)
        (set! i (+ i 1))
    })))

(define check
  (lambda (board i j n)
    (call/cc
      (lambda (ret)
        ;; 检查行
        (define count 0)
        (while (< count RANK) {
            (if (== (get_cell board i count) n) (ret #f))
            (set! count (+ count 1))
        })
        ;; 检查列
        (set! count 0)
        (while (< count RANK) {
            (if (== (get_cell board count j) n) (ret #f))
            (set! count (+ count 1))
        })
        ;; 检查所在宫格
        (define row_from (if (< i 3) 0 (if (< i 6) 3 (if (< i 9) 6 (ret #f)))))
        (define col_from (if (< j 3) 0 (if (< j 6) 3 (if (< j 9) 6 (ret #f)))))
        (define count_i row_from)
        (define count_j col_from)
        (while (< count_i (+ row_from 3)) {
            (set! count_j col_from)
            (while (< count_j (+ col_from 3)) {
                (if (== (get_cell board count_i count_j) n) (ret #f))
                (set! count_j (+ count_j 1))
            })
            (set! count_i (+ count_i 1))
        })
        #t))))

(define solve_shudu
  (lambda (board)
    (call/cc
      (lambda (ret)
        (define i 0)
        (define j 0)
        (define n 0)
        (while (< i RANK) {
            (set! j 0)
            (while (< j RANK) {
                (if (== 0 (get_cell board i j)) {
                    (define nlist (List.shuffle RANK)) ;; [0,RANK)的乱序列表
                    (set! n 0)
                    (while (< n RANK) {
                        (define rn (+ 1 (get_item nlist n)))
                        (if (check board i j rn) {
                            (set_cell board i j rn)
                            (if (solve_shudu board) (ret #t))
                            (set_cell board i j 0)
                        })
                        (set! n (+ n 1))
                    })
                    (ret #f)
                })
                (set! j (+ j 1))
            })
            (set! i (+ i 1))
        })
        #t))))

; 断言计数（治理：统一 ✅/❌ 输出 + 末尾 PASS/FAIL 统计）
(define sdh_pass 0)
(define sdh_fail 0)
(define sdh_check
  (lambda (ok name idx expected actual)
    (if ok
        (begin (set! sdh_pass (+ sdh_pass 1))
               (display "✅ PASS ") (display name) (display idx) (newline))
        (begin (set! sdh_fail (+ sdh_fail 1))
               (display "❌ FAIL ") (display name) (display idx)
               (display "  expected=") (display expected)
               (display " actual=") (display actual) (newline)))))
(define sdh_summary
  (lambda ()
    (display "PASS: ") (display sdh_pass) (display "  FAIL: ") (display sdh_fail) (newline)))

;; 解的有效性判定：每行/每列/每个 3x3 宫都必须是 1..9 的排列。
;; 注意：题目由 List.shuffle 随机求解，故只断言“解合法”，不断言具体数字。
(define sdh_has (lambda (x lst)
  (if (null? lst) #f (if (== x (car lst)) #t (sdh_has x (cdr lst))))))
(define sdh_all-1to9 (lambda (lst)
  (and (sdh_has 1 lst) (sdh_has 2 lst) (sdh_has 3 lst)
       (sdh_has 4 lst) (sdh_has 5 lst) (sdh_has 6 lst)
       (sdh_has 7 lst) (sdh_has 8 lst) (sdh_has 9 lst))))
(define sdh_col-iter (lambda (b i j acc)
  (if (< i 0) acc (sdh_col-iter b (- i 1) j (cons (get_item (get_item b i) j) acc)))))
(define sdh_col (lambda (b j) (sdh_col-iter b 8 j '())))
(define sdh_block-j (lambda (b bi bj i j acc)
  (if (== j 3) acc
      (sdh_block-j b bi bj i (+ j 1)
                   (cons (get_item (get_item b (+ (* bi 3) i)) (+ (* bj 3) j)) acc)))))
(define sdh_block-i (lambda (b bi bj i acc)
  (if (== i 3) acc
      (sdh_block-i b bi bj (+ i 1) (sdh_block-j b bi bj i 0 acc)))))
(define sdh_block (lambda (b bi bj) (sdh_block-i b bi bj 0 '())))

(define run
  (lambda () {
    (display "解数独测试：") (newline)
    (display "  注意：因问题为随机生成，在有限内存下可能因VM区耗尽而失败，此为正常现象。") (newline)
    (display "是否有解？")
    (define sdh_solved (solve_shudu board))
    (if sdh_solved {
        (display "有解，解为：")
        (newline)
        (show board)
        (newline)
    } {
        (display "无解。")
        (newline)
    })
    (sdh_check sdh_solved "shudu-solvable-" 0 #t sdh_solved)
    (define r 0)
    (while (< r 9) {
      (sdh_check (sdh_all-1to9 (get_item board r)) "row-" r #t (sdh_all-1to9 (get_item board r)))
      (set! r (+ r 1))
    })
    (define c 0)
    (while (< c 9) {
      (sdh_check (sdh_all-1to9 (sdh_col board c)) "col-" c #t (sdh_all-1to9 (sdh_col board c)))
      (set! c (+ c 1))
    })
    (define bi 0)
    (while (< bi 3) {
      (define bj 0)
      (while (< bj 3) {
        (sdh_check (sdh_all-1to9 (sdh_block board bi bj))
                   "block-" (+ (* bi 10) bj)
                   #t (sdh_all-1to9 (sdh_block board bi bj)))
        (set! bj (+ bj 1))
      })
      (set! bi (+ bi 1))
    })
    (sdh_summary)
  })
)
