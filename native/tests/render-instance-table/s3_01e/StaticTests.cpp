#include "renderer/pipeline/GlobalDescriptorSetManager.h"
#include "platform/BasePlatform.h"
#include "platform/interfaces/modules/ISystemWindow.h"
#include "platform/empty/modules/SystemWindowManager.h"
#include "core/assets/Material.h"
#include "core/assets/EffectAsset.h"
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
#include "renderer/pipeline/custom/NativeRenderGraphUtils.h"
using namespace cc;
using namespace cc::scene;
#if defined(S3_TEST_FIXED_CAMERA_HOST)
namespace cc::render {
bool dispatchFixtureGraph(NativePipeline &, const scene::RenderScene &, const scene::Camera &, uint32_t);
}
#endif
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
        const bool replay = entry == "Replay" || entry == "ReplayMaintain";
        const bool off = entry == "Off";
        const bool maintain = entry == "Maintain" || entry == "ReplayMaintain";
        auto mode=off?gate::Mode::Off:(maintain?gate::Mode::Maintain:gate::Mode::Verify);
        gate::Agreement peer{2,301202,1,true,mode,gate::Scope::StaticModels,true};
        gate::Bootstrap cfg{peer,true,true,true,true,true,true,true,true,gate::Octree::Disabled};
        CHECK(gate::decideAtBootstrap(cfg,peer)==!off);

        using namespace cc::render;
        baseline::beginFrame(501);
        auto manager=std::make_shared<SystemWindowManager>();
        CHECK(BasePlatform::getPlatform()->registerInterface(manager)&&manager->init()==0);
        ISystemWindowInfo win{};win.width=64;win.height=64;
        CHECK(manager->createWindow(win));
        pipeline::GlobalDSManager::setDescriptorSetLayout();
        pipeline::localDescriptorSetLayoutResizeMaxJoints(std::min((device->getCapabilities().maxVertexUniformVectors - 38) / 3,256U));
        auto* mem=boost::container::pmr::get_default_resource();
        LayoutGraphData layout{mem};
        auto passID=layout.add_vertex(RenderStage_{},"default");
        auto phase=layout.add_vertex(RenderPhase_{},"default",passID);
        std::ostringstream stream(std::ios::binary);
        BinaryOutputArchive archive(stream,mem);save(archive,layout);
        auto bytes=stream.str();
        ccstd::vector<unsigned char> serialized(bytes.begin(),bytes.end());
        auto* module=Factory::init(device,serialized);
        CHECK(module);printf("module initialized\n");
        {
            Root root(device);
            // No application or game is started in this fixture. Supply the real
            // server window returned by Root's own platform-window factory.
            auto* serverWindow=manager->getWindow(ISystemWindow::mainWindowId);
            CHECK(serverWindow);
            root._mainRenderWindow=root.createRenderWindowFromSystemWindow(serverWindow);
            CHECK(root.getMainWindow()&&root.getMainWindow()->getSwapchain());
            root.setCurWindow(root.getMainWindow());
            root._debugView=std::make_unique<pipeline::DebugView>();
            printf("empty window\n");
            CHECK(root.setRenderPipeline());
            auto *pipeline=dynamic_cast<NativePipeline*>(root.getPipeline());CHECK(pipeline);
            printf("pipeline activated\n");
            printf("root set\n");auto &scene=*root.createScene({"isolated"});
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

            IntrusivePtr<EffectAsset> effect=ccnew EffectAsset();
            IShaderInfo shader{};shader.name="qa-flat";shader.hash=571;
            shader.glsl3.vert="in vec3 a_position; void main(){gl_Position=vec4(a_position,1.0);}";
            shader.glsl3.frag="precision highp float; out vec4 frag; void main(){frag=vec4(1.0);}";
            shader.glsl4=shader.glsl3;shader.glsl1=shader.glsl3;
            shader.attributes.push_back({"a_position",gfx::Format::RGB32F});
            for(uint32_t rate=0;rate<4;++rate){IDescriptorInfo descriptor{};descriptor.rate=rate;shader.descriptors.push_back(descriptor);}
            ITechniqueInfo tech{};IPassInfoFull pass{};pass.program=shader.name;
            BlendStateInfo blending;BlendTargetInfo bt;bt.blend=true;blending.targets=BlendTargetInfoList{bt};pass.blendState=blending;
            tech.passes.push_back(pass);
            effect->setTechniques({tech});effect->setShaders({shader});
            pipeline->programLibrary->addEffect(effect.get());printf("effect added\n");
            IntrusivePtr<Material> material=ccnew Material();
            IMaterialInfo info{};info.effectAsset=effect.get();material->initialize(info);
            CHECK(material->getPasses()&&material->getPasses()->size()==1);
            const auto& ps=material->getPasses()->at(0);CHECK(ps&&ps->getPhaseID()==phase&&ps->getShaderVariant());
            printf("material and pass initialized phase=%u\n",phase);

            IntrusivePtr<Model> retained[6];IntrusivePtr<Node> kept[6];
            if(entry=="Cycle"){
                CHECK(!device->hasFeature(gfx::Feature::INSTANCED_ARRAYS));
                printf("EmptyDevice INSTANCED_ARRAYS=false\n");
                IntrusivePtr<Model> obj[6];IntrusivePtr<Node> owner[6];Registration receipt0[6];
                const char* names[]={"A","X","B","C","D","E"};
                uint32_t masks[]={1,8,2,4,16,32};
                for(unsigned i=0;i<6;++i){
                    obj[i]=ccnew Model();auto* m=obj[i].get();m->initialize();
                    owner[i]=ccnew Node(names[i]);owner[i]->setLayer(masks[i]);
                    owner[i]->setPosition(float(10+5*i),0,0);
                    m->setNode(owner[i].get());m->setTransform(owner[i].get());
                    m->setVisFlags(static_cast<Layers::Enum>(0));m->setCastShadow(i==0||i==2);
                    if(i!=1){
                        m->initSubModel(0,list[0].get(),material.get());
                        m->updateTransform(1);m->updateUBOs(1);
                        CHECK(m->getLocalBuffer()&&m->getSubModels()[0]->getShader(0));
                    }
                }
                auto reg=[&](RenderScene& target,unsigned i,uint64_t lease)->bool{
                    InstanceAction a(target,*obj[i],InstanceAction::Intent::Attach);
                    a.attach(target,*obj[i],{InstanceBuild::Source::MeshRenderer,obj[i].get(),owner[i].get(),i==1?nullptr:mesh.get(),lease,1});
                    return a.finish(true,receipt0[i])&&SceneInstances::active();
                };
                auto check=[&](RenderScene& target,Camera& view,uint32_t mask,bool shadow,const std::string& expected)->bool{
                    view.setVisibility(mask);CameraQuery query;query.key.camera=&view;
                    if(!shadow&&(!query.capture.allocate(target.getModels().size())||!query.sample(target)))return false;
                    ccstd::vector<const Model*> old;
                    sceneCulling(nullptr,target,view,view.getFrustum(),shadow,false,nullptr,old,shadow?nullptr:&query);
                    std::string text;
                    for(auto* z:old)for(unsigned i=0;i<6;++i)if(obj[i].get()==z)text+=names[i];
                    bool ok=shadow||SceneInstances::compare(target,query.capture,old.data(),old.size(),nullptr);
                    printf("cycle mask=%u shadow-legacy=%d expected=%s old=%s match=%d count=%zu\n",mask,shadow,expected.c_str(),text.c_str(),ok,old.size());
                    return ok&&text==expected&&text.size()==old.size();
                };
                IntrusivePtr<Camera> ca=ccnew Camera(device),cb=ccnew Camera(device);
                auto& pair=*root.createScene({"pair"});
                for(unsigned i:{0U,3U,2U})CHECK(reg(pair,i,30+i));
                CHECK(check(pair,*ca,1,false,"A")&&check(pair,*cb,2,false,"B"));
                CHECK(check(pair,*ca,3,true,"AB"));
                CHECK(check(pair,*cb,2,false,"B")&&check(pair,*ca,1,false,"A"));
                for(unsigned i:{0U,3U,2U})pair.removeModel(obj[i].get());
                CHECK(check(pair,*ca,3,false,""));
                for(unsigned i:{0U,1U,2U,3U,4U})CHECK(reg(scene,i,60+i));
                CHECK(check(scene,*ca,63,false,"AXBCD"));
                auto oldB=receipt0[2].handle;scene.removeModel(obj[2].get());CHECK(reg(scene,5,66));
                CHECK(receipt0[5].handle.slot==oldB.slot&&receipt0[5].handle.generation>oldB.generation);
                CHECK(check(scene,*ca,63,false,"AXCDE"));CHECK(check(scene,*cb,1,false,"A"));
                cb->setVisibility(1);CameraQuery prior;prior.key.camera=cb.get();
                CHECK(prior.capture.allocate(5)&&prior.sample(scene));
                ccstd::vector<const Model*> visible;
                sceneCulling(nullptr,scene,*cb,cb->getFrustum(),false,false,nullptr,visible,&prior);
                CHECK(visible.size()==1&&visible[0]==obj[0].get());
                auto oldE=receipt0[5].handle;scene.removeModel(obj[5].get());CHECK(reg(scene,5,67));
                CHECK(receipt0[5].handle.slot==oldE.slot&&receipt0[5].handle.generation>oldE.generation);
                CHECK(!SceneInstances::compare(scene,prior.capture,visible.data(),visible.size(),nullptr));
                CHECK(check(scene,*cb,1,false,"A"));CHECK(check(scene,*ca,63,false,"AXCDE"));
                scene.removeModel(obj[1].get());CHECK(check(scene,*ca,63,false,"ACDE"));
                CHECK(check(pair,*ca,63,false,""));
                CHECK(check(scene,*ca,63,false,"ACDE"));
                for(unsigned i:{0U,3U,4U,5U})scene.removeModel(obj[i].get());
                CHECK(check(scene,*ca,63,false,""));root.destroyScene(&pair);
                CHECK(SceneInstances::active());
                // Public Model::destroy is a deliberate stop while the trial is active.
                // Keep detached objects alive until after the normal shutdown.
                for(unsigned i=0;i<6;++i){retained[i]=obj[i];kept[i]=owner[i];}
                printf("real AXBCD->AXCDE->ACDE same-address hidden edit rejected\n");
            }
            IntrusivePtr<Camera> cam=ccnew Camera(device);cam->setVisibility(UINT32_MAX);
            IntrusivePtr<Model> objects[3];IntrusivePtr<Node> nodes[3];Registration receipt[3];
            for(int i=0;i!=3;++i){
                objects[i]=ccnew Model();auto* m=objects[i].get();m->initialize();
                nodes[i]=ccnew Node(i==0?"A":i==1?"X":"C");
                m->setNode(nodes[i].get());m->setTransform(nodes[i].get());
                nodes[i]->setLayer(1U<<i);
                if(entry=="Positions" || entry=="Execute" || off || maintain || entry=="One" ||
                   replay || entry=="Public")nodes[i]->setPosition(float(10+5*i),0.F,0.F);
                if(i!=1){
                    m->initSubModel(0,list[0].get(),material.get());
                    printf("submodel ready %d\n",i);m->updateTransform(1);m->updateUBOs(1);
                    CHECK(m->getSubModels().size()==1&&m->getSubModels().at(0)->getShader(0)&&m->getLocalBuffer());
                }
                if(off){scene.addModel(m);CHECK(!SceneInstances::active());continue;}
                InstanceAction act(scene,*m,InstanceAction::Intent::Attach);
                act.attach(scene,*m,{InstanceBuild::Source::MeshRenderer,m,nodes[i].get(),i==1?nullptr:mesh.get(),uint64_t(11+i),1});
                auto& a=receipt[i];CHECK(act.finish(true,a));
                CHECK(i==1? (a.specialSerial&& !a.handle.tableId):(!a.specialSerial&&a.handle.tableId&&a.handle.generation));
                printf("registered idx=%d life=%llu table=%llu slot=%u generation=%u serial=%llu\n",i,a.lifetime,a.handle.tableId,a.handle.slot,a.handle.generation,a.specialSerial);
            }
            {
                SceneCulling ctx{SceneCulling::allocator_type{}};
                RenderGraph rg{RenderGraph::allocator_type{}};
                auto par=rg.add_vertex(Queue_{},std::piecewise_construct,std::make_tuple(phase,passID),std::forward_as_tuple("default"),std::tuple<>(),std::tuple<>(),std::tuple<>());
                for(int i=0;i<3;++i)rg.add_vertex(Scene_{},std::piecewise_construct,std::make_tuple(&scene,cam.get(),SceneFlags::BLEND),std::make_tuple("scene"+std::to_string(i)),std::tuple<>(),std::tuple<>(),std::tuple<>(),par);
                const auto metrics = [&]() {
                    const auto *state = SceneInstances::current(scene);
                    return state ? state->metrics() : SceneInstances::Metrics{};
                };
                // S2 covers both ordinary models even when the camera hides C.
                // Its first preparation fills both rows. Later graphs must read stable rows again.
                const auto checkSync = [&](unsigned frame, const SceneInstances::Metrics &previous) {
                    const auto current = metrics();
                    const unsigned requests = off ? 0U : 1U;
                    const unsigned changed = frame == 501 ? 2U * requests : 0U;
                    const unsigned readback = !off && !maintain ? 96U : 0U;
                    printf("S2 frame=%u active=%d requests=%llu batches=%llu inspected=%llu changed=%llu bytes=%llu copied=%llu\n",
                           frame, int(SceneInstances::active()), current.requests - previous.requests,
                           current.batches - previous.batches, current.inspected - previous.inspected,
                           current.changed - previous.changed, current.bytes - previous.bytes, current.copied - previous.copied);
                    return SceneInstances::active() == !off && current.requests - previous.requests == requests &&
                           current.batches - previous.batches == requests && current.inspected - previous.inspected == 2U * requests &&
                           current.changed - previous.changed == changed && current.bytes - previous.bytes == 33U * changed &&
                           current.copied - previous.copied == readback && current.failures == previous.failures;
                };
                const auto initial = metrics();
                auto before=SceneInstances::cameraCounts();ctx.buildRenderQueues(rg,layout,*pipeline);
                CHECK(ctx.numFrustumCulling==1&&ctx.numRenderQueues==1&&ctx.renderQueueQueryIndex.size()==3);
                auto& visible=ctx.frustumCullingResults.at(0);CHECK(visible.size()==3);
                for(int i=0;i<3;++i)CHECK(visible[i]==objects[i].get());
                auto& queue=ctx.renderQueues.at(0);auto &draws=queue.transparentQueue.instances;
                printf("visible=AXC, draws=%zu\n",draws.size());CHECK(draws.size()==2);
                CHECK(draws.at(0).subModel==objects[0]->getSubModels()[0].get()&&draws.at(1).subModel==objects[2]->getSubModels()[0].get());
                CHECK(draws[0].priority==draws[1].priority&&draws[0].hash==draws[1].hash&&draws[0].depth==draws[1].depth&&draws[0].shaderID==draws[1].shaderID);
                printf("tied transparent keys priority=%u hash=%u depth=%f shader=%u\n",draws[0].priority,draws[0].hash,draws[0].depth,draws[0].shaderID);
                CHECK(draws.at(0).passIndex==0&&draws.at(1).passIndex==0);
                // Direct construction performs S2 synchronization without an S3 source.
                const auto after = SceneInstances::cameraCounts();
                CHECK(checkSync(501, initial));
                CHECK(after.matched == before.matched && after.rejected == before.rejected);
                CHECK(!CameraAdmission::consuming(ctx));
                IntrusivePtr<gfx::RenderPass> rp=device->createRenderPass(gfx::RenderPassInfo{});
                auto *cb=device->getCommandBuffer();
                ccstd::pmr::vector<bool> valid{false,true,false,true};RenderGraphFilter passes{&valid};
                for(unsigned i=1;i<4;++i)if(passes(i)){
                    const auto target=ctx.renderQueueQueryIndex.at(i).renderQueueTarget.value;CHECK(target==0);
                    queue.recordCommands(cb,rp.get(),0,SceneFlags::BLEND);
                    printf("recorded vertex=%u target=0 transparent A,C\n",i);
                }
                baseline::endFrame();rp->destroy();ctx.clear();

                if(entry=="Blank"){RenderGraph blank{mem};pipeline->executeRenderGraph(blank);printf("empty executor completed\n");}
                if(entry=="Execute"||entry=="Shared"||off||maintain||entry=="One"||entry=="Public"||
                   replay||entry=="Verify"){
                    baseline::beginFrame(502);
                    if(entry=="One")cam->setVisibility(1);
                    IntrusivePtr<Node> viewNode=ccnew Node("camera");cam->setNode(viewNode.get());cam->attachToScene(&scene);
                    gfx::TextureInfo ti{};ti.type=gfx::TextureType::TEX2D;ti.usage=gfx::TextureUsageBit::COLOR_ATTACHMENT;ti.format=gfx::Format::RGBA8;ti.width=64;ti.height=64;
                    IntrusivePtr<gfx::Texture> first=device->createTexture(ti),last=device->createTexture(ti);
                    pipeline->addExternalTexture("exportA",first.get(),ResourceFlags::COLOR_ATTACHMENT);
                    pipeline->addExternalTexture("exportC",last.get(),ResourceFlags::COLOR_ATTACHMENT);
                    pipeline->addRenderTarget("unused",ti.format,64,64,ResourceResidency::MANAGED);
                    auto& lg=pipeline->programLibrary->layoutGraph;
                    pipeline->beginSetup();auto& graph=pipeline->renderGraph;
                    // Native pass builder below does not need the game clock. The material
                    // has no per-pass constants. Use the real pass graph constructor.
                    for(const auto& out:{"exportA","unused","exportC"}){
                        if(entry=="Shared"&&std::string(out)=="unused")continue;
                        auto [pid,lid]=addRenderPassVertex(graph,lg,64,64,1,0,"default");
                        NativeRenderPassBuilder create(pipeline,&graph,pid,&lg,lid);
                        create.addRenderTarget(out,gfx::LoadOp::CLEAR,gfx::StoreOp::STORE,gfx::Color{});
                        std::unique_ptr<RenderQueueBuilder> queued(create.addQueue(QueueHint::RENDER_TRANSPARENT,"default",""));
                        const auto parent=graph.num_vertices()-1;
                        CHECK(graph.holds<Queue_>(parent));
                        auto sid=graph.add_vertex(Scene_{},std::piecewise_construct,std::make_tuple(&scene,cam.get(),SceneFlags::BLEND),std::forward_as_tuple("scene"),std::tuple<>(),std::tuple<>(),std::tuple<>(),parent);
                        printf("native graph pass=%u scene=%u output=%s\n",unsigned(pid),unsigned(sid),out);
                    }
                    pipeline->endSetup();printf("real executor enter\n");
                    // Replay keeps the graph and scene identical across fixed / public / fixed.
                    for (unsigned step = 0; step < (replay ? 3U : 1U); ++step) {
                        if (step) baseline::beginFrame(502 + step);
                        const auto previous = metrics();
                        const auto counts = SceneInstances::cameraCounts();
                        bool fixed = false;
#if defined(S3_TEST_FIXED_CAMERA_HOST)
                        fixed = entry != "Public" && step != 1;
                        if (fixed) {
                            CHECK(dispatchFixtureGraph(*pipeline, scene, *cam, entry == "Shared" ? 2U : 3U));
                        }
#else
                        CHECK(!replay);
#endif
                        if (!fixed) {
                            pipeline->executeRenderGraph(graph);
                        }
                        CHECK(checkSync(502 + step, previous));
                        const auto checked = SceneInstances::cameraCounts();
                        const unsigned expectedMatches = fixed && mode == gate::Mode::Verify;
                        CHECK(checked.matched - counts.matched == expectedMatches && checked.rejected == counts.rejected);
                        CHECK(!CameraAdmission::consuming(pipeline->nativeContext.sceneCulling));
                        printf("S3 frame=%u fixed=%d matched=%llu rejected=%llu\n", 502 + step, int(fixed),
                               checked.matched - counts.matched, checked.rejected - counts.rejected);
                        baseline::endFrame();
                    }
                    printf("real executor returned\n");
                    cam->detachFromScene();cam->setNode(nullptr);
                }
                if(entry=="Edit"){
                    CameraQuery check;check.key.camera=cam.get();CHECK(check.capture.allocate(3)&&check.sample(scene));
                    ccstd::vector<const Model*> old;
                    sceneCulling(nullptr,scene,*cam,cam->getFrustum(),false,false,nullptr,old,&check);
                    CHECK(old.size()==3&&SceneInstances::compare(scene,check.capture,old.data(),old.size(),nullptr));
                    const auto emitted = [&]() {
                        unsigned count = 0;
                        check.capture.ordered([&](auto...) { ++count; });
                        return count;
                    };
                    CHECK(emitted() == 3 && check.capture.firstMismatch() == UINT32_MAX);
                    CHECK(!SceneInstances::compare(scene,check.capture,nullptr,old.size(),nullptr));
                    CHECK(emitted() == 0 && check.capture.firstMismatch() == UINT32_MAX);
                    CHECK(SceneInstances::compare(scene,check.capture,old.data(),old.size(),nullptr));
                    auto wrong = old;
                    wrong[1] = old[2];
                    CHECK(!SceneInstances::compare(scene,check.capture,wrong.data(),wrong.size(),nullptr));
                    CHECK(emitted() == 0 && check.capture.firstMismatch() == 1);
                    CHECK(!SceneInstances::compare(scene,check.capture,nullptr,old.size(),nullptr));
                    CHECK(emitted() == 0 && check.capture.firstMismatch() == UINT32_MAX);
                    CHECK(SceneInstances::compare(scene,check.capture,old.data(),old.size(),nullptr));
                    CHECK(emitted() == 3 && check.capture.firstMismatch() == UINT32_MAX);
                    printf("reset: success, global, retry, position 1, global, retry\n");
                    scene.removeModel(objects[0].get());
                    InstanceAction re(scene,*objects[0],InstanceAction::Intent::Attach);
                    Registration now{};
                    re.attach(scene,*objects[0],{InstanceBuild::Source::MeshRenderer,objects[0].get(),nodes[0].get(),mesh.get(),14,1});
                    CHECK(re.finish(true,now)&&now.handle.slot==receipt[0].handle.slot&&now.handle.generation!=receipt[0].handle.generation);
                    CHECK(!SceneInstances::compare(scene,check.capture,old.data(),old.size(),nullptr));
                    CameraQuery fresh;fresh.key.camera=cam.get();CHECK(fresh.capture.allocate(3)&&fresh.sample(scene));old.clear();
                    sceneCulling(nullptr,scene,*cam,cam->getFrustum(),false,false,nullptr,old,&fresh);
                    CHECK(old.size()==3&&old[0]==objects[1].get()&&old[1]==objects[2].get()&&old[2]==objects[0].get());
                    CHECK(SceneInstances::compare(scene,fresh.capture,old.data(),old.size(),nullptr));
                    printf("same-address edit AXC to XCA stale rejected fresh accepted\n");
                }
            }
            for(auto& m:objects)scene.removeModel(m.get());
            CHECK(SceneInstances::active()==!off);
            if(!off)SceneInstances::stop();
            for(auto& m:retained)if(m)m->destroy();
            for(auto& m:objects)m->destroy();
            material->destroy();mesh->destroy();

        }
        Factory::destroy(module);delete module;
        BasePlatform::getPlatform()->unregisterInterface(manager);
        device->destroy();
        device->release();
    }
    engine->cleanup();
    
    printf("PASS\n"); return 0;
}

extern void cocos_destroy();
int main(int argc, const char **argv){int rc = cocos_main(argc,argv); cocos_destroy(); return rc;}
