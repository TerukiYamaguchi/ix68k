/* ixturbodrv.x の常駐部。先頭はデバイスヘッダ（drv.h の struct ix_device）。
 * DOS コールの差し替えは docs/ix68k-internals/design/turbo_design.md を参照。 */
    .equ    WORK_SIZE,  2858
    .equ    W_FORM,     ix_header + 22 + 6
    .equ    W_OLD_EXEC, ix_header + 22 + 8
    .equ    W_OLD_EXIT, W_OLD_EXEC + 4
    .equ    W_OLD_EXIT2, W_OLD_EXEC + 8
    .equ    W_OLD_KEEPPR, W_OLD_EXEC + 12
    .equ    W_REQUEST,  ix_header + 22 + 36
    .equ    DOS_GETPDB, 0xff81

    .text
    .global ix_header, ix_strategy, ix_interrupt
    .global ix_exec_hook, ix_exit_hook, ix_exit2_hook, ix_keeppr_hook

ix_header:
    .long   -1                  /* 次のデバイス */
    .word   0x8000              /* キャラクタデバイス */
    .long   ix_strategy
    .long   ix_interrupt
    .ascii  "IXTURBO "
    .space  WORK_SIZE           /* struct ix_work。常駐時に初期化する */

ix_strategy:
    move.l  %a5,W_REQUEST
    rts

/* 応答するのは DEVICE= の初期化だけ。コマンドで常駐した場合はすべてエラー */
ix_interrupt:
    movem.l %d0-%d7/%a0-%a6,-(%sp)
    movea.l W_REQUEST,%a5
    tst.w   W_FORM
    bne.s   1f
    tst.b   2(%a5)
    bne.s   1f
    move.l  %a5,-(%sp)
    jsr     ix_device_init      /* 常駐範囲の外。初期化のときだけ呼ばれる */
    addq.l  #4,%sp
    bra.s   2f
1:  move.b  #0x03,3(%a5)
    move.b  #0x50,4(%a5)
2:  movem.l (%sp)+,%d0-%d7/%a0-%a6
    rts

/* _EXEC。元の処理はモード 0 でも子が走る前に戻り、その時点の実行中プロセスは子。
 * a6（引数）は元の処理が進めるので、判定に使う値は呼ぶ前に取り出す。 */
ix_exec_hook:
    movem.l %d0-%d2/%a0-%a1,-(%sp)
    move.w  (%a6),%d0
    tst.b   %d0
    beq.s   exec_run
    cmpi.b  #4,%d0
    bne.s   1f
    .short  DOS_GETPDB          /* モード 4: 実行中のプロセスがこれから走る子 */
    move.l  %d0,-(%sp)
    jsr     ix_try_activate
    addq.l  #4,%sp
1:  movem.l (%sp)+,%d0-%d2/%a0-%a1
    movea.l W_OLD_EXEC,%a0
    jmp     (%a0)

exec_run:
    movem.l (%sp)+,%d0-%d2/%a0-%a1
    .short  DOS_GETPDB
    move.l  %d0,-(%sp)          /* 呼び出し元のプロセス */
    moveq   #0x4b,%d0           /* ディスパッチと同じく d0 = コール番号、a0 = 処理の番地 */
    movea.l W_OLD_EXEC,%a0
    jsr     (%a0)
    move.l  %d0,-(%sp)          /* 元の戻り値 */
    .short  DOS_GETPDB
    cmp.l   4(%sp),%d0          /* 変わっていなければ起動に失敗 */
    beq.s   1f
    move.l  %d0,-(%sp)
    jsr     ix_try_activate
    addq.l  #4,%sp
1:  move.l  (%sp)+,%d0
    addq.l  #4,%sp
    rts

/* 終了系。\may_remove は、常駐させたプロセス自身の終了なら常駐を取り消すかどうか */
    .macro  exit_body may_remove, old
    movem.l %d0-%d2/%a0-%a1,-(%sp)
    .short  DOS_GETPDB
    pea     \may_remove
    move.l  %d0,-(%sp)
    jsr     ix_on_exit
    addq.l  #8,%sp
    movem.l (%sp)+,%d0-%d2/%a0-%a1
    movea.l \old,%a0
    jmp     (%a0)
    .endm

ix_exit_hook:
    exit_body 1, W_OLD_EXIT
ix_exit2_hook:
    exit_body 1, W_OLD_EXIT2
ix_keeppr_hook:
    exit_body 0, W_OLD_KEEPPR
