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
            SceneCulling ctx{SceneCulling::allocator_type{}};
            for(unsigned test=0;test<10;++test) {
                baseline::beginFrame(400+test);
                struct EndFrame { ~EndFrame(){baseline::endFrame();} } finishFrame;
                LayoutGraphData layout{boost::container::pmr::get_default_resource()};
                const auto passID=layout.add_vertex(RenderStage_{},"test");
                const auto phaseA=layout.add_vertex(RenderPhase_{},"A",passID);
                const auto phaseB=layout.add_vertex(RenderPhase_{},"B",passID);
                ctx.clear();
                RenderGraph rg{RenderGraph::allocator_type{}};
                auto addQueue=[&](uint32_t phase) {
                    return rg.add_vertex(Queue_{},std::piecewise_construct,std::make_tuple(phase,passID),std::forward_as_tuple("phase"),std::tuple<>(),std::tuple<>(),std::tuple<>(),RenderGraph::null_vertex());
                };
                auto a=addQueue(phaseA),b=addQueue(phaseB);
                auto add=[&](uint32_t parent, SceneFlags flags) {
                    return rg.add_vertex(Scene_{},std::piecewise_construct,std::make_tuple(&scene,camera.get(),flags),std::forward_as_tuple("camera"),std::tuple<>(),std::tuple<>(),std::tuple<>(),parent);
                };
                auto v0=add(a,SceneFlags::OPAQUE);
                auto v1=add(a,SceneFlags::BLEND);
                auto v2=add(a,SceneFlags::OPAQUE);
                auto v3=add(b,SceneFlags::OPAQUE);
                ctx.collectCullingQueries(rg);
                CHECK(ctx.numFrustumCulling==1&&ctx.numRenderQueues==2&&ctx.renderQueueQueryIndex.size()==4);
                auto target=[&](uint32_t v){return ctx.renderQueueQueryIndex.at(v).renderQueueTarget.value;};
                CHECK(target(v0)==target(v1)&&target(v1)==target(v2)&&target(v2)!=target(v3));
                CHECK(any(ctx.renderQueues[target(v0)].sceneFlags&SceneFlags::BLEND));
                CameraBatch batch;batch.begin(1);batch.fence=400+test;CHECK(batch.count==1);
                auto &plane=*camera->getFrustum().planes[0];const float saved=plane.d;
                CHECK(ctx.renderQueueIndex.size()==2);
                auto last=ctx.renderQueueIndex.begin();const auto firstID=last->second.value;
                ++last;const auto endID=last->second.value;
                CHECK(firstID!=endID&&++last==ctx.renderQueueIndex.end());
                // Keep our own model owner and order, never a reference to batch or context storage.
                ccstd::vector<const Model*> legacy;
                {
                    auto& query=batch.queries[0];
                    auto& idx=ctx.frustumCullings.at(&scene).resultIndex;
                    CHECK(idx.size()==1);query.key=idx.begin()->first;
                    auto& list=ctx.frustumCullingResults.at(0);CHECK(list.empty());
                    CHECK(query.capture.allocate(1)&&query.sample(scene));
                    sceneCulling(nullptr,scene,*camera,camera->getFrustum(),false,false,nullptr,list,&query);
                    CHECK(list.size()==1&&list[0]==model.get());
                    legacy.assign(list.begin(),list.end());
                    baseline::recordQuery(0,list.data(),1,1,camera.get(),nullptr,0,false,nullptr);
                    switch(test){
                    case 1: ctx.renderQueues[endID].camera=other.get();break;
                    case 2: plane.d=saved+1.F;break;
                    case 3: camera->setVisibility(0);break;
                    case 4: SceneInstances::interrupt(&scene);break;
                    case 5: SceneInstances::beginGraph();break;
                    case 6: idx.begin()->second.value=1;break;
                    case 7: query.capture.accept(0);break;
                    }
                }
                const auto before=SceneInstances::cameraCounts();
                if(test==8){
                    ctx.clear();
                    CHECK(ctx.renderQueueIndex.empty()&&ctx.numRenderQueues==0);
                }
                fillCheckedQueues(ctx,&batch);
                CHECK(!batch.queries&&batch.count==0);
                const auto after=SceneInstances::cameraCounts();
                const auto ok=after.matched-before.matched, refused=after.rejected-before.rejected;
                CHECK(ok==unsigned(test==0||test==9)&&refused==unsigned(test>0&&test<8));
                CHECK(legacy.size()==1&&legacy[0]==model.get());
                printf("frame=%u firstTarget=%u lastTarget=%u remaining=%u matches=%llu rejects=%llu old=%zu released=1\n",
                       400+test,firstID,endID,ctx.numRenderQueues,
                       static_cast<unsigned long long>(ok),static_cast<unsigned long long>(refused),legacy.size());
                if(test==8)continue;
                CHECK(ctx.frustumCullingResults.at(0)==legacy);
                baseline::afterCulling(&ctx);
                baseline::afterCullingTrace(&ctx,&rg,&layout);
                plane.d=saved;camera->setVisibility(UINT32_MAX);
                if(test==0){
                    ccstd::pmr::vector<bool> enabled(v3+1,false);
                    enabled[v0]=true;enabled[v2]=true;
                    RenderGraphFilter valid{&enabled};
                    IntrusivePtr<gfx::RenderPass> pass=device->createRenderPass(gfx::RenderPassInfo{});
                    unsigned count=0;
                    for(auto v:{v0,v1,v2})if(valid(v)){
                        auto& queue=ctx.renderQueues.at(target(v));CHECK(queue.empty());
                        queue.recordCommands(device->getCommandBuffer(),pass.get(),0,SceneFlags::OPAQUE);
                        printf("consume=%u queue=%u draws=0\n",v,target(v));++count;
                    }
                    CHECK(count==2);pass->destroy();
                }
            }
            CameraBatch empty;empty.begin(0);CHECK(!empty.count);
            CameraBatch cap;cap.begin(uint64_t(UINT32_MAX)+1);CHECK(!cap.count);
            ctx.clear();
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
