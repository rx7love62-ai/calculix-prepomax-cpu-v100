#ifndef CCX_PHASE_PROFILE_H
#define CCX_PHASE_PROFILE_H
/* GCC cleanup runs on every ordinary return from the lexical scope. */
typedef struct {
    const char *name;
    double started;
    unsigned long thread_id;
    int enabled;
} CCXPhaseScope;
CCXPhaseScope ccx_phase_enter(const char *name);
void ccx_phase_leave(CCXPhaseScope *scope);
int ccx_reduction_threads(int original_threads);
int ccx_reduction_parallel(long long items);
#define CCX_PROFILE_SCOPE(name) \
    CCXPhaseScope ccx_profile_scope __attribute__((cleanup(ccx_phase_leave))) = ccx_phase_enter(name)

/* Aggregate many fine-grained samples into one JSONL record. */
typedef struct {
    const char *name;
    double started, elapsed;
    long long samples;
    unsigned long thread_id;
} CCXPhaseAccumulator;
void ccx_phase_accumulate(CCXPhaseAccumulator *total, const CCXPhaseScope *sample);
void ccx_phase_emit_accumulator(const CCXPhaseAccumulator *total);

#endif
