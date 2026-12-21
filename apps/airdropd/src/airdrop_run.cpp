#include <cstdio>
#include <cstdint>
#include <exception>

extern "C" int main(int argc, char **argv);

extern "C" void __register_frame_info(const void *begin, void *ob);
extern "C" char __EH_FRAME_BEGIN__[];

static uint64_t g_fde_object[64] __attribute__((aligned(16)));
static bool g_cxx_ready;

static void cxx_runtime_init(void)
{
    if (g_cxx_ready)
        return;
    g_cxx_ready = true;
    __register_frame_info(__EH_FRAME_BEGIN__, g_fde_object);
}

extern "C" void airdrop_run(void)
{
    cxx_runtime_init();
    try {
        char arg0[] = "airdropd";
        char arg1[] = "--diag";
        char arg2[] = "--rx-workers";
        char arg3[] = "1";
        char arg4[] = "--tx-ampdu";
        char arg5[] = "--rx-reorder-timeout-ms";
        char arg6[] = "5";
        char *args[] = { arg0, arg1, arg2, arg3, arg4, arg5, arg6, nullptr };
        (void)main(7, args);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[airdropd] fatal exception: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "[airdropd] fatal unknown exception\n");
    }
    std::fflush(stderr);
}
