#pragma once

#include <mol/bricks/page.h>
#include <mol/mem/mem.h>
#include <mol/prop/prop.h>

// Hand-written root base for the `mol/bricks/tests/BricksTree.view.tree`
// fixture.
//
// molc maps `$bricks_tree_root` to `BricksTreeRoot` in the including
// translation unit (only `cx_` refs are qualified) and generates
// `BricksTree: public BricksTreeRoot` from the tree. The generated bind() wires
// child properties to the *owner's* peers, so the owner class has to declare
// them: `rows?` on the list binds `this->RowsMem()`. The `submit?` peer is not
// declared here: molc generates both the declaration and an empty definition of
// `virtual void addRow()` on the generated class, which an app subclass
// overrides. The generated header includes the brick headers used by its tree;
// the hand-written base only includes the brick it derives from.
class BricksTreeRoot: public cx::Page {
public:
    CX_PROP_MEM(u32, Rows)
};
