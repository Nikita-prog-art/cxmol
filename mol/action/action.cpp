#include <mol/action/action.h>

#include <std/dbg/insist.h>

namespace cx {
    void Action::run() const {
        STD_INSIST(fn != nullptr);
        fn(ctx);
    }
}
