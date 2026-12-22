#pragma once

#include "core/Log.h"

// Ends a function that the host calls, whose body is a try block. Nothing here throws
// on purpose, but running out of memory does, and a caller in C or C# cannot catch it:
// the game would be gone, with nothing in its log.
#define XGU_CATCH(result)                                                                                              \
    catch (...) {                                                                                                      \
        ::xgu::logException(__func__);                                                                                 \
        return result;                                                                                                 \
    }
