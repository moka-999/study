#ifndef RK_TIMING_FIELDS_H
#define RK_TIMING_FIELDS_H

#define RK_CMD_SET_TIMING_BASE 0x25U
#define RK_TIMING_INDEX_COUNT 16U

/* Listed in PC field order. Each row gives the RK 0x43 index and the external
 * name. Its setting command is 0x25 + index. Index 2 is reserved; Freq uses
 * its own 0x35 exchange and never appears in this table.
 */
#define RK_TIMING_FIELDS(FIELD)                                                                                        \
    FIELD(0, "CASWriteLatency")                                                                                        \
    FIELD(1, "CASReadLatency")                                                                                         \
    FIELD(3, "tREFI")                                                                                                  \
    FIELD(4, "tWR")                                                                                                    \
    FIELD(5, "tRTP")                                                                                                   \
    FIELD(6, "tRCD")                                                                                                   \
    FIELD(7, "tRP")                                                                                                    \
    FIELD(8, "tRASmin")                                                                                                \
    FIELD(9, "tRASmax")                                                                                                \
    FIELD(10, "tWTR")                                                                                                  \
    FIELD(11, "tRFCmin")                                                                                               \
    FIELD(12, "tFAW")                                                                                                  \
    FIELD(13, "tCCD")                                                                                                  \
    FIELD(14, "tRRD")                                                                                                  \
    FIELD(15, "BL")

#endif
