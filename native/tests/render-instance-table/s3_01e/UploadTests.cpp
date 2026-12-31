// Isolated Native fixture, real engine server backend and V8, no JS content.
#include "cocos/renderer/pipeline/custom/NativeSceneCulling.cpp"
#include "core/Root.h"
#include "scene/LODGroup.h"
#include "renderer/GFXDeviceManager.h"
#include "bindings/jswrapper/SeApi.h"
#include <cstdio>
using namespace cc;
using namespace cc::scene;
namespace gate = cc::scene::instanceTableStartup;
#define CHECK(x) do { if(!(x)) {printf("failure line %d: %s\n",__LINE__,#x); return 1;} } while(false)
int cocos_main(int argc, const char **argv) {
    setbuf(stdout,nullptr);
    printf("native isolated headless start\n");
    se::ScriptEngine runtime;
    auto *engine = se::ScriptEngine::getInstance();
    CHECK(engine==&runtime && engine->init());
    printf("real V8 initialized\n");
    {
        se::AutoHandleScope scope;
        auto *device = gfx::DeviceManager::create();
        CHECK(device && gfx::EmptyDevice::getInstance() == device);
        {
            Root root(device);
            IntrusivePtr<Mesh> mesh=ccnew Mesh();
            Mesh::IStruct input{};
            Mesh::IVertexBundle vb{};
            vb.view.count=3;vb.view.length=36;vb.view.offset=0;vb.view.stride=12;
            vb.attributes.emplace_back(gfx::Attribute{"a_position",gfx::Format::RGB32F});
            input.vertexBundles.push_back(vb);
            Mesh::ISubMesh tri{};
            tri.primitiveMode=gfx::PrimitiveMode::TRIANGLE_LIST;
            tri.vertexBundelIndices.emplace_back(0);
            input.primitives.push_back(tri);
            Uint8Array data(36);
            const float xyz[9]={0,0,0,1,0,0,0,1,0};
            memcpy(data.buffer()->getData(),xyz,sizeof(xyz));
            mesh->reset({input,data});
            mesh->initialize();
            const auto& list=mesh->getRenderingSubMeshes();
            CHECK(list.size()==1&&list[0]->getMesh()==mesh.get()&&list[0]->getSubMeshIdx().value()==0);
            printf("triangle real Mesh initialize: one submesh, vertex buffers=%zu pipeline=%p\n",list[0]->getVertexBuffers().size(),(void*)root.getPipeline());
            CHECK(!list[0]->getVertexBuffers().empty());
            // SubModel::initialize needs the pipeline and local descriptor-set layout.
            printf("static ready=%d; no forged Pass, program, layout, binding or ownership\n",root.getPipeline()!=nullptr);
            mesh->destroy();
        }
        device->destroy();
        device->release();
    }
    engine->cleanup();
    
    printf("PASS\n"); return 0;
}

extern void cocos_destroy();
int main(int argc, const char **argv){int rc = cocos_main(argc,argv); cocos_destroy(); return rc;}
