/* コマンドとして実行したときの入口。起動時のレジスタ: a0 = メモリ管理ポインタ、a1 = プログラムの終わり */
    .equ    DOS_SETBLOCK, 0xff4a
    .equ    DOS_EXIT2,    0xff4c
    .equ    STACK_SIZE,   4096

    .text
    .global ix_start
ix_start:
    lea     ix_stack_top,%sp
    move.l  %a1,%d0
    sub.l   %a0,%d0
    sub.l   #16,%d0
    move.l  %d0,-(%sp)
    pea     16(%a0)
    .short  DOS_SETBLOCK
    addq.l  #8,%sp
    jsr     ix_command_main
    move.w  %d0,-(%sp)
    .short  DOS_EXIT2

    .bss
    .even
    .space  STACK_SIZE
ix_stack_top:
