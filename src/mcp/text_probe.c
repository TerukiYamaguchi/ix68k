#include "mcp/text_probe.h"

#include "mc68000/cpu.h"
#include "mc68000/debug.h"
#include <string.h>

#define MC68K_SR_SUPERVISOR 0x2000u /* SR の S ビット */

typedef struct {
    mc68k_state_t *cpu;
    mcp_text_probe_def_t defs[MC68K_MAX_ENTRY_PROBES];
    size_t count;
    int enabled;
    uint32_t cond_miss;
    uint32_t cond_err;
} text_probe_state_t;

static text_probe_state_t s_state;

static int read_u32(mc68k_state_t *cpu, uint32_t addr, uint32_t *out) {
    uint8_t bytes[4];
    if (mc68k_debug_read_bytes(cpu, addr, bytes, sizeof(bytes)) != 0)
        return -1;
    *out = ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) |
           bytes[3];
    return 0;
}

static int read_operand(mc68k_state_t *cpu, const mc68k_regs_t *regs,
                        const mcp_text_probe_operand_t *op, uint32_t *out) {
    if (op->source == MCP_TEXT_PROBE_DREG) {
        *out = regs->d[op->index];
        return 0;
    }
    if (op->source == MCP_TEXT_PROBE_AREG) {
        *out = regs->a[op->index];
        return 0;
    }
    return read_u32(cpu, regs->a[7] + (uint32_t)op->stack_offset, out);
}

static int operand_valid(const mcp_text_probe_operand_t *op) {
    return op->source <= MCP_TEXT_PROBE_STACK &&
           (op->source == MCP_TEXT_PROBE_STACK || op->index <= 7);
}

static mcp_text_probe_operand_t value_operand(const mcp_text_probe_def_t *def) {
    return (mcp_text_probe_operand_t){.source = def->value_source,
                                      .index = def->value_index,
                                      .stack_offset = def->stack_offset};
}

typedef enum { COND_PASS, COND_MISS, COND_ERR } cond_result_t;

static cond_result_t eval_cond(mc68k_state_t *cpu, const mc68k_regs_t *regs,
                               const mcp_text_probe_def_t *def) {
    uint32_t ptr, actual;
    if (read_operand(cpu, regs, &def->cond_ptr, &ptr) != 0 ||
        read_u32(cpu, ptr + (uint32_t)def->cond_offset, &actual) != 0)
        return COND_ERR;
    return actual == def->cond_value ? COND_PASS : COND_MISS;
}

/* 長さを求める。0以下・読出し失敗は -1（何も出さない）。 */
static int eval_len(mc68k_state_t *cpu, const mc68k_regs_t *regs,
                    const mcp_text_probe_def_t *def, uint32_t *out) {
    uint32_t a, b = 0;
    if (read_operand(cpu, regs, &def->len_a, &a) != 0)
        return -1;
    if (def->has_len_b && read_operand(cpu, regs, &def->len_b, &b) != 0)
        return -1;
    int32_t len = (int32_t)(a - b);
    if (len <= 0)
        return -1;
    *out = (uint32_t)len;
    return 0;
}

static void text_probe_hit(mc68k_state_t *cpu, unsigned id, uint32_t pc, void *ctx) {
    text_probe_state_t *state = ctx;
    if (!state || id >= state->count)
        return;
    const mcp_text_probe_def_t *def = &state->defs[id];
    mc68k_regs_t regs;
    mc68k_get_regs(cpu, &regs);
    if (def->supervisor_only && !(regs.sr & MC68K_SR_SUPERVISOR))
        return;
    if (def->has_cond) {
        cond_result_t result = eval_cond(cpu, &regs, def);
        if (result == COND_MISS)
            state->cond_miss++;
        if (result == COND_ERR)
            state->cond_err++;
        if (result != COND_PASS)
            return;
    }
    uint32_t len = 0;
    if (def->has_len && eval_len(cpu, &regs, def, &len) != 0)
        return;
    const mcp_text_probe_operand_t value_op = value_operand(def);
    uint32_t value;
    if (read_operand(cpu, &regs, &value_op, &value) != 0) {
        (void)mcp_text_event_emit(pc, def->source, def->probe, def->encoding, def->x, def->y,
                                  def->attr, MCP_TEXT_EVENT_READ_ERROR, NULL, 0);
        return;
    }
    if (def->action == MCP_TEXT_PROBE_EMIT_STRING && def->has_len) {
        (void)mcp_text_event_capture_bytes(cpu, pc, def->source, def->probe, def->encoding,
                                           def->x, def->y, def->attr, value, len,
                                           def->max_length);
    } else if (def->action == MCP_TEXT_PROBE_EMIT_STRING) {
        (void)mcp_text_event_capture_cstring(cpu, pc, def->source, def->probe, def->encoding,
                                             def->x, def->y, def->attr, value, def->max_length);
    } else if (def->action == MCP_TEXT_PROBE_EMIT_CHAR) {
        uint8_t bytes[4];
        for (unsigned i = 0; i < def->value_width; ++i)
            bytes[i] = (uint8_t)(value >> ((def->value_width - 1u - i) * 8u));
        (void)mcp_text_event_emit(pc, def->source, def->probe, def->encoding, def->x, def->y,
                                  def->attr, 0, bytes, def->value_width);
    } else {
        (void)mcp_text_event_emit(pc, def->source, def->probe, def->encoding, def->x, def->y,
                                  def->attr, 0, NULL, 0);
    }
}

int mcp_text_probe_enable(mc68k_state_t *cpu, const mcp_text_probe_def_t *defs, size_t count) {
    if (!cpu || !defs || count == 0 || count > MC68K_MAX_ENTRY_PROBES)
        return -1;
    uint32_t pcs[MC68K_MAX_ENTRY_PROBES];
    for (size_t i = 0; i < count; ++i) {
        const mcp_text_probe_def_t *def = &defs[i];
        if ((def->pc & 1u) || def->value_source > MCP_TEXT_PROBE_STACK ||
            (def->value_source != MCP_TEXT_PROBE_STACK && def->value_index > 7) ||
            def->action > MCP_TEXT_PROBE_SET_CURSOR ||
            (def->action == MCP_TEXT_PROBE_EMIT_STRING &&
             (def->max_length == 0 || def->max_length > MCP_TEXT_EVENT_MAX_PAYLOAD)) ||
            (def->has_len &&
             (def->action != MCP_TEXT_PROBE_EMIT_STRING || !operand_valid(&def->len_a) ||
              (def->has_len_b && !operand_valid(&def->len_b)))) ||
            (def->has_cond && (!def->supervisor_only || !operand_valid(&def->cond_ptr))) ||
            (def->action == MCP_TEXT_PROBE_EMIT_CHAR && def->value_width != 1 &&
             def->value_width != 2 && def->value_width != 4))
            return -1;
        pcs[i] = def->pc;
    }
    text_probe_state_t next = {.cpu = cpu, .count = count, .enabled = 1};
    memcpy(next.defs, defs, count * sizeof(*defs));
    if (mc68k_set_entry_probes(cpu, pcs, count, text_probe_hit, &s_state) != 0)
        return -1;
    s_state = next;
    return 0;
}

void mcp_text_probe_disable(mc68k_state_t *cpu) {
    if (s_state.enabled && (!cpu || cpu == s_state.cpu))
        mc68k_clear_entry_probes(s_state.cpu);
    memset(&s_state, 0, sizeof(s_state));
}

int mcp_text_probe_is_enabled(void) {
    return s_state.enabled;
}

void mcp_text_probe_cond_stats(uint32_t *miss, uint32_t *err) {
    if (miss)
        *miss = s_state.cond_miss;
    if (err)
        *err = s_state.cond_err;
}
