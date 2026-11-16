#pragma once

#include <mol/action/action.h>
#include <mol/mem/mem.h>
#include <mol/prop/prop.h>
#include <mol/view/view.h>

// Stub component bases for the molc fixtures. The generated headers name their
// bases without a namespace, so these live in the global namespace. They are
// deliberately tiny: the point is to prove the generated bind() compiles and
// wires real properties, not to be bricks.
class MolcStubBase: public cx::View {
public:
    int changes = 0;

    void propChanged() {
        ++changes;
        invalidate();
    }

    CX_PROP_TEXT(Title)
    CX_PROP(int, Count)
    CX_PROP(bool, Enabled)
    CX_PROP_MEM(int, Draft)
};

class MolcStubInput: public MolcStubBase {
public:
    CX_PROP_TEXT(Hint)
    CX_PROP_MEM(int, Value)
    CX_PROP_ACTION(Click)
};
