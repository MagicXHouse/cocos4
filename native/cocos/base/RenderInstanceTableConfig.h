#pragma once

#ifndef CC_USE_RENDER_INSTANCE_TABLE
    #define CC_USE_RENDER_INSTANCE_TABLE 0
#endif

#if defined(_WIN32) && defined(_MSC_VER) && defined(__cplusplus) && !defined(__clang__) && !defined(SWIG) && !defined(SWIGCOCOS)
    #if CC_USE_RENDER_INSTANCE_TABLE == 1
        #pragma detect_mismatch("CC_USE_RENDER_INSTANCE_TABLE", "1")
    #elif CC_USE_RENDER_INSTANCE_TABLE == 0
        #pragma detect_mismatch("CC_USE_RENDER_INSTANCE_TABLE", "0")
    #else
        #error CC_USE_RENDER_INSTANCE_TABLE must be 0 or 1
    #endif
#endif
