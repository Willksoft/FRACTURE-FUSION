#include "nodes/nodes.h"

namespace ff {

const Registry& Registry::builtin() {
    static const Registry registry = [] {
        Registry r;
        nodes::registerPrimitives(r);
        nodes::registerTransform(r);
        nodes::registerNoise(r);
        nodes::registerScatter(r);
        nodes::registerFracture(r);
        nodes::registerExplode(r);
        nodes::registerRigid(r);
        nodes::registerParticles(r);
        nodes::registerGas(r);
        nodes::registerLiquid(r);
        nodes::registerLook(r);
        nodes::registerMerge(r);
        nodes::registerObj(r);
        return r;
    }();
    return registry;
}

}  // namespace ff
