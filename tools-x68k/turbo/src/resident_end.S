/* 常駐部の終端。リンク順は head.o resident.o match.o resident_end.o の順にする */
    .text
    .global ix_resident_end
    .even
ix_resident_end:
