#include "renderer/pipeline/GlobalDescriptorSetManager.h"
#include <sstream>
#include "renderer/pipeline/custom/BinaryArchive.h"
#include "renderer/pipeline/custom/LayoutGraphSerialization.h"
#include "renderer/pipeline/custom/RenderingModule.h"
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
        // Synthetic bootstrap facts for a fresh isolated process. Never used by a host.
        CHECK(argc==2);
        const std::string entry(argv[1]);
        bool off=entry=="Off",maintain=entry=="Maintain";
        auto mode=off?gate::Mode::Off:(maintain?gate::Mode::Maintain:gate::Mode::Verify);
        gate::Agreement peer{2,301202,1,true,mode,gate::Scope::StaticModels,true};
        gate::Bootstrap cfg{peer,true,true,true,true,true,true,true,true,gate::Octree::Disabled};
        CHECK(gate::decideAtBootstrap(cfg,peer)==!off);
        {
            Root root(device);
            auto &scene=*root.createScene({"isolated"});
            IntrusivePtr<Model> model=ccnew Model();
            model->initialize();
            IntrusivePtr<Node> node=ccnew Node("visual");
            model->setNode(node.get());
            model->setTransform(node.get());
            InstanceBuild build{InstanceBuild::Source::MeshRenderer,model.get(),node.get(),nullptr,11,1};
            InstanceAction action(scene,*model,InstanceAction::Intent::Attach);
            Registration reg;
            action.attach(scene,*model,build);
            CHECK(action.finish(true,reg)&&reg.specialSerial&&scene.getModels().size()==1);
            printf("attached life=%llu serial=%llu\n",reg.lifetime,reg.specialSerial);
            IntrusivePtr<Camera> camera=ccnew Camera(device);
            camera->setVisibility(UINT32_MAX);
            using namespace cc::render;
            IntrusivePtr<Camera> other=ccnew Camera(device);other->setVisibility(UINT32_MAX);

            pipeline::GlobalDSManager::setDescriptorSetLayout();
            auto* mem=boost::container::pmr::get_default_resource();
            LayoutGraphData layout{mem};
            std::ostringstream stream(std::ios::binary);
            BinaryOutputArchive archive(stream,mem);
            save(archive,layout);
            auto bytes=stream.str();
            ccstd::vector<unsigned char> serialized(bytes.begin(),bytes.end());
            auto* module=Factory::init(device,serialized);
            CHECK(module);printf("real factory active, empty layout bytes=%zu\n",bytes.size());
            auto* pipeline=dynamic_cast<NativePipeline*>(Factory::createPipeline());
            CHECK(pipeline&&pipeline->getPipelineSceneData());
            // No window outputs or game. Activation is required for command buffers and the light pool.
            CHECK(pipeline->activate(nullptr));
            printf("standalone pipeline activated\\n");
            {
            SceneCulling ctx{SceneCulling::allocator_type{}};
                RenderGraph rg{RenderGraph::allocator_type{}};
                auto addQueue=[&](uint32_t phase) {
                    return rg.add_vertex(Queue_{},std::piecewise_construct,std::make_tuple(phase,0U),std::forward_as_tuple("phase"),std::tuple<>(),std::tuple<>(),std::tuple<>(),RenderGraph::null_vertex());
                };
                auto a=addQueue(11),b=addQueue(13);
                auto add=[&](uint32_t parent, SceneFlags flags) {
                    return rg.add_vertex(Scene_{},std::piecewise_construct,std::make_tuple(&scene,camera.get(),flags),std::forward_as_tuple("camera"),std::tuple<>(),std::tuple<>(),std::tuple<>(),parent);
                };
                auto v0=add(a,SceneFlags::OPAQUE);
                auto v1=add(a,SceneFlags::BLEND);
                auto v2=add(a,SceneFlags::OPAQUE);
                auto v3=add(b,SceneFlags::OPAQUE);

            ctx.buildRenderQueues(rg,layout,*pipeline);
            CHECK(ctx.numFrustumCulling==1&&ctx.numRenderQueues==2&&ctx.renderQueueQueryIndex.size()==4);
            const auto& list=ctx.frustumCullingResults.at(0);
            CHECK(list.size()==1&&list.at(0)==model.get());
            CHECK(ctx.renderQueues.at(0).empty()&&ctx.renderQueues.at(1).empty());
            printf("real buildRenderQueues nodes=4 queries=1 queues=2 visible=1 old=visual draws=0\n");
            ctx.clear();
            }
            if(entry=="Execute"){
                RenderGraph noPass{mem};
                pipeline->executeRenderGraph(noPass);
                printf("real executor: empty graph completed\n");
            }
            pipeline->destroy();
            delete pipeline;
            Factory::destroy(module);
            delete module;
            scene.removeModel(model.get());
            CHECK(SceneInstances::active()&&scene.getModels().empty());
            CHECK(SceneInstances::sample(scene));
            printf("removed and sampled empty\n");
            SceneInstances::stop();
            CHECK(!SceneInstances::active()&&!SceneInstances::sample(scene)&&!gate::decideAtBootstrap(cfg,peer));
            printf("stopped and locked\n");
        }
        device->destroy();
        device->release();
    }
    engine->cleanup();
    
    printf("PASS\n"); return 0;
}

extern void cocos_destroy();
int main(int argc, const char **argv){int rc = cocos_main(argc,argv); cocos_destroy(); return rc;}
