#include <mol/action/action.h>

#include <std/dbg/insist.h>

namespace cx {
    void Action::run() const {
        if (memberFn != nullptr) {
            memberFn(object, memberStorage);
            return;
        }

        STD_INSIST(fn != nullptr);
        fn(ctx);
    }
}
