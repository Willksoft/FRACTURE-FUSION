#include "nodes/nodes.h"

namespace ff {

namespace {

Registry& shared() {
    static Registry registry = [] {
        Registry r;
        nodes::registerPrimitives(r);
        nodes::registerTransform(r);
        nodes::registerNoise(r);
        nodes::registerModeling(r);
        nodes::registerSubdivide(r);
        nodes::registerReduce(r);
        nodes::registerExpression(r);
        nodes::registerSoft(r);
        nodes::registerBoolean(r);
        nodes::registerCurves(r);
        nodes::registerLSystem(r);
        nodes::registerTerrain(r);
        nodes::registerScatter(r);
        nodes::registerFracture(r);
        nodes::registerExplode(r);
        nodes::registerRigid(r);
        nodes::registerParticles(r);
        nodes::registerGas(r);
        nodes::registerLiquid(r);
        nodes::registerUv(r);
        nodes::registerLook(r);
        nodes::registerMerge(r);
        nodes::registerImages(r);
        nodes::registerRotoTrack(r);
        nodes::registerPython(r);
        nodes::registerObj(r);
        nodes::registerCharacter(r);
        nodes::registerBones(r);
        nodes::registerPaint(r);
        nodes::registerVolumes(r);
        nodes::registerAlembic(r);
        nodes::registerAi(r);
        nodes::registerCameraTrack(r);
        nodes::registerFilm(r);
        nodes::registerSets(r);
        nodes::registerObject(r);
        nodes::registerOutdoors(r);
        nodes::registerFoley(r);
        nodes::registerImageTo3d(r);
        nodes::registerHuman(r);
        nodes::registerVoice(r);
        nodes::registerLibrary(r);
        return r;
    }();
    return registry;
}

}  // namespace

const Registry& Registry::builtin() { return shared(); }
void Registry::extend(NodeType type) { shared().add(std::move(type)); }

}  // namespace ff
