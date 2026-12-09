/* One external C client per engine, built against the installed package: it
 * gets the engine and uses the two thread functions of the contract. */
#include <sandboxer/sandboxer.h>

#include <stdio.h>

#define JOIN_(a, b, c) a##b##c
#define JOIN(a, b, c) JOIN_(a, b, c)
SBX_API const sbx_engine *JOIN(sbx_, SBX_EXAMPLE_ENGINE, _engine)(void);

int main(void) {
    const sbx_engine *engine = JOIN(sbx_, SBX_EXAMPLE_ENGINE, _engine)();
    if (!engine || engine->abi_version != SBX_ABI_VERSION) return 1;
    const int before = sbx_thread_count();
    sbx_set_thread_count(1);
    const int one = sbx_thread_count();
    sbx_set_thread_count(before);
    printf("%-16s %d thread(s), then %d, then %d\n", engine->id, before, one, sbx_thread_count());
    return before >= 1 && one == 1 && sbx_thread_count() == before ? 0 : 1;
}
