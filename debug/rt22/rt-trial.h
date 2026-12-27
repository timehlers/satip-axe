/* Transport-independent trial. No physical addresses or MMIO here.
 * The backend must read back all state changes and bound each operation.
 * A failed reset leaves both the payload and vector intact. */
enum outcome {
    BLOCKED, STAGE_FAILED, VECTOR_FAILED, RELEASE_FAILED, TIMEOUT,
    WRONG_CORE, HEARTBEAT, RESET_FAILED, RESTORE_FAILED, INVALID_REPLY,
    ALREADY_TRIED, MAILBOX_OK, MAILBOX_TIMEOUT, BAD_ANSWER,
    BENCH_OK, BENCH_TIMEOUT, BAD_DATA, CACHE_ACTIVE
};
struct mailbox_io {
    void (*send)(unsigned);
    unsigned (*receive)(void);
};
#define JOBS 16
static enum outcome exchange_jobs(const struct mailbox_io *io, unsigned *done)
{
    unsigned prior = 0;
    *done = 0;
    for (unsigned i = 1; i <= JOBS; ++i) {
        /* Distinct 32-bit words, including wraparound in the calculation. */
        unsigned value = 0x12345679u * i;
        unsigned expected = value * 5u + 7u;
        io->send(value);
        for (unsigned poll = 0; poll < 10; ++poll) {
            unsigned answer = io->receive();
            if (answer == prior)
                continue;
            if (answer != expected)
                return BAD_ANSWER;
            prior = answer;
            ++*done;
            break;
        }
        if (*done != i)
            return MAILBOX_TIMEOUT;
    }
    return MAILBOX_OK;
}
struct sample { unsigned magic, prr, count; };
struct trial {
    int (*ready)(void);
    int (*entry_validated)(void);
    int (*stage_and_verify)(void);
    int (*install_vector)(void);
    int (*release)(void);
    struct sample (*poll_20ms)(void);
    int (*hold_reset)(void);
    int (*restore_vector)(void);
    void (*clear_image)(void);
#ifdef AXE_LAB_WDT
    int (*watchdog_ready)(void);
#endif
    enum outcome (*exchange)(void);
};

/* One zero-initialized guard per boot. Caller holds the RT mutex and
 * passes only the exact, manually supplied command from a privileged write. */
struct trial_guard { unsigned used; };
static enum outcome run_trial(const struct trial *t, struct trial_guard *guard,
                              const char *cmd, unsigned long len)
{
    static const char confirm[] = "start-rt-once\n";
    unsigned prev = 0, changes = 0, prr = 0;
    enum outcome result = VECTOR_FAILED;
    if (guard->used)
        return ALREADY_TRIED;
    if (!cmd || len != sizeof(confirm) - 1 || memcmp(cmd, confirm, len))
        return BLOCKED;
    if (!t->ready() || !t->entry_validated())
        return BLOCKED;
#ifdef AXE_LAB_WDT
    if (!t->watchdog_ready())
        return BLOCKED;
#endif
    guard->used = 1;
    if (!t->stage_and_verify()) {
        t->clear_image();
        return STAGE_FAILED;
    }
    if (!t->install_vector())
        goto cleanup;
    result = RELEASE_FAILED;
#ifdef AXE_LAB_WDT
    if (!t->watchdog_ready())
        goto cleanup;
#endif
    if (!t->release())
        goto cleanup;
    result = TIMEOUT;
    for (unsigned i = 0; i < 100; ++i) {
        struct sample s = t->poll_20ms();
        if (!s.magic && !prr)
            continue;
        if (s.magic != 0x52543430 || (prr && s.prr != prr) || s.count < prev) {
            result = INVALID_REPLY;
            break;
        }
        if (!(s.prr & 128)) {
            result = WRONG_CORE;
            break;
        }
        prr = s.prr;
        if (s.count > prev && ++changes >= 3) {
            result = t->exchange ? t->exchange() : HEARTBEAT;
            break;
        }
        prev = s.count;
    }
cleanup:
    if (!t->hold_reset())
        return RESET_FAILED;
    if (!t->restore_vector())
        return RESTORE_FAILED;
    t->clear_image();
    return result;
}
