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
#include "renderer/pipeline/PipelineSceneData.h"
#include "renderer/pipeline/custom/NativeCameraPass.h"
#include "renderer/pipeline/custom/NativePipelineTypes.h"
#include "renderer/pipeline/custom/NativeBuiltinUtils.h"
#include "scene/RenderScene.h"
#include "scene/Skybox.h"
#include "scene/instance-table/SceneInstances.h"
#include "render-baseline/BaselineRecorder.h"
#include <thread>
#include "core/Root.h"
#include "scene/LODGroup.h"
#include "renderer/GFXDeviceManager.h"
#include "bindings/jswrapper/SeApi.h"
#include <cstdio>
#include "renderer/pipeline/custom/NativeRenderGraphUtils.h"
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
        CHECK(argc == 3 || argc == 4);
        const std::string entry(argv[1]), test(argv[2]);
        const std::string sortCase = argc == 4 ? argv[3] : "";
        const bool candidate = entry == "Candidate";
        const bool off = entry == "Off";
        const bool maintain = entry == "Maintain";
        CHECK(off || candidate || maintain || entry == "Verify");
        const bool multi = test == "Parts";
        const auto mode = off ? gate::Mode::Off : candidate ? gate::Mode::Candidate :
                          maintain ? gate::Mode::Maintain : gate::Mode::Verify;
        gate::Agreement peer{2, 301202, candidate ? 3U : 1U, true, mode, gate::Scope::StaticModels, true};
        gate::Bootstrap cfg{peer,true,true,true,true,true,true,true,true,gate::Octree::Disabled};
        CHECK(gate::decideAtBootstrap(cfg,peer)==!off);

        using namespace cc::render;
        baseline::beginFrame(601);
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
            if (multi) input.primitives.push_back(tri);
            Uint8Array data(36);
            const float xyz[9]={0,0,0,1,0,0,0,1,0};
            memcpy(data.buffer()->getData(),xyz,sizeof(xyz));
            mesh->reset({input,data});
            mesh->initialize();
            const auto& list=mesh->getRenderingSubMeshes();
            CHECK(list.size()==(multi ? 2 : 1)&&list[0]->getMesh()==mesh.get()&&list[0]->getSubMeshIdx().value()==0);
            printf("triangle real Mesh initialize: shared geometry, vertex buffers=%zu pipeline=%p\n",list[0]->getVertexBuffers().size(),(void*)root.getPipeline());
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
            if (multi) tech.passes.push_back(pass);
            effect->setTechniques({tech});effect->setShaders({shader});
            pipeline->programLibrary->addEffect(effect.get());printf("effect added\n");
            IntrusivePtr<Material> material=ccnew Material();
            IMaterialInfo info{};info.effectAsset=effect.get();material->initialize(info);
            CHECK(material->getPasses()&&material->getPasses()->size()==(multi ? 2 : 1));
            const auto& ps=material->getPasses()->at(0);CHECK(ps&&ps->getPhaseID()==phase&&ps->getShaderVariant());
            printf("material and pass initialized phase=%u\n",phase);

            // Logical IDs are Node names. Two cameras may share the same result
            // but each view owns a different color attachment and a draw interval.
            using PassEntry = NativeCameraPass;
            using Reason = CameraDispatch::Reason;
            const std::string names = "AXBCDES";
            const unsigned layers[] = {1, 8, 2, 4, 16, 32, 64};
            const float x[] = {10, 15, 20, 30, 40, 50, 60};
            IntrusivePtr<Model> models[7];
            IntrusivePtr<Node> nodes[7];
            Registration receipt[7];
            const bool cycle = test == "Cycle" || test == "RemoveSpecial";
            const bool abc = test == "Views" || test == "Reverse" || test == "Depth";
            const bool drawSpecial = test == "Excluded";
            const std::string initial = cycle ? "AXBCD" : abc ? "ACB" : "AXC";
            auto prepare = [&](size_t i) {
                models[i] = ccnew Model();
                auto *m = models[i].get();
                m->initialize();
                nodes[i] = ccnew Node(names.substr(i, 1));
                nodes[i]->setLayer(layers[i]);
                nodes[i]->setPosition(x[i], 0.F, 0.F);
                m->setNode(nodes[i].get());
                m->setTransform(nodes[i].get());
                m->setVisFlags(static_cast<Layers::Enum>(0));
                if (i != 1 || drawSpecial) {
                    for (size_t part = 0; part < list.size(); ++part) {
                        m->initSubModel(part, list[part].get(), material.get());
                    }
                    m->updateTransform(1);
                    m->updateUBOs(1);
                }
                nodes[i]->updateWorldTransform();
            };
            auto attach = [&](size_t i) {
                prepare(i);
                Model *m = models[i].get();
                if (off) {
                    scene.addModel(m);
                    return !SceneInstances::active();
                }
                InstanceAction act(scene, *m, InstanceAction::Intent::Attach);
                const bool excluded = i == 1 && drawSpecial;
                const auto source = excluded ? InstanceBuild::Source::DirectGeometry : InstanceBuild::Source::MeshRenderer;
                act.attach(scene, *m, {source, m, nodes[i].get(), i == 1 ? nullptr : mesh.get(), 11 + i, 1});
                if (!act.finish(true, receipt[i])) return false;
                const auto &r = receipt[i];
                printf("ATTACH %c table=%llu slot=%u gen=%u serial=%llu\n", names[i], r.handle.tableId,
                       r.handle.slot, r.handle.generation, r.specialSerial);
                return i == 1 ? r.specialSerial && !r.handle.tableId : !r.specialSerial && r.handle.tableId && r.handle.generation;
            };
            for (char id : initial) CHECK(attach(names.find(id)));
            if (cycle) {
                scene.removeModel(models[2].get());
                CHECK(attach(5));
                CHECK(receipt[2].handle.slot == receipt[5].handle.slot);
                CHECK(receipt[2].handle.generation != receipt[5].handle.generation);
                if (test == "RemoveSpecial") scene.removeModel(models[1].get());
            }

            IntrusivePtr<Camera> cameras[3];
            IntrusivePtr<Node> eye[3];
            IntrusivePtr<gfx::Texture> targets[3];
            const char *outputs[] = {"out0", "out1", "out2"};
            PassEntry::View views[3]{};
            gfx::TextureInfo ti{};
            ti.type = gfx::TextureType::TEX2D;
            ti.usage = gfx::TextureUsageBit::COLOR_ATTACHMENT;
            ti.format = gfx::Format::RGBA8;
            ti.width = ti.height = 64;
            for (unsigned i = 0; i < 3; ++i) {
                cameras[i] = ccnew Camera(device);
                eye[i] = ccnew Node("eye" + std::to_string(i));
                eye[i]->updateWorldTransform();
                cameras[i]->setNode(eye[i].get());
                cameras[i]->setVisibility(UINT32_MAX);
                scene.addCamera(cameras[i].get());
                targets[i] = device->createTexture(ti);
                pipeline->addExternalTexture(outputs[i], targets[i].get(), ResourceFlags::COLOR_ATTACHMENT);
                views[i] = {cameras[0].get(), outputs[i]};
            }
            Camera &cam = *cameras[0];
            unsigned count = 2;
            unsigned unique = 1;
            if (test == "Views" || test == "Reverse") {
                count = unique = 3;
                for (unsigned i = 0; i < count; ++i) {
                    cameras[i]->setVisibility(i + 1);
                    views[i].camera = cameras[test == "Views" ? i : 2 - i].get();
                }
            } else if (test == "Shared") {
                count = 3;
                unique = 2;
                views[2].camera = cameras[1].get();
                cameras[1]->setVisibility(1);
            } else if (test == "One") {
                count = 1;
                cam.setVisibility(1);
            } else if (test == "Depth") {
                cam.setVisibility(3);
                cam.setForward({1.F, 0.F, 0.F});
            } else if (test == "Empty") {
                cam.setVisibility(0);
            } else if (test == "Mask") {
                cam.setVisibility(1);
                nodes[0]->setLayer(3);
                nodes[1]->setLayer(0);
                models[3]->setVisFlags(static_cast<Layers::Enum>(1));
            } else if (test == "NoNode") {
                models[0]->setVisFlags(static_cast<Layers::Enum>(1));
                models[0]->setNode(nullptr);
            } else if (test == "Disabled") {
                models[0]->setEnabled(false);
            } else if (test == "Bounds") {
                for (unsigned i : {0U, 3U}) {
                    IntrusivePtr<geometry::AABB> box = ccnew geometry::AABB();
                    box->setHalfExtents(1, 1, 1);
                    box->setCenter(x[i], 0, 0);
                    models[i]->setWorldBounds(box.get());
                }
                auto &plane = *cam.getFrustum().planes[0];
                plane.n.set(1, 0, 0);
                plane.d = 31; // C tangent, A outside, X has no bounds
            }
            IntrusivePtr<LODGroup> group;
            if (test == "Lod") {
                group = ccnew LODGroup();
                group->setNode(nodes[0].get());
                group->setEnabled(true);
                for (unsigned i : {0U, 3U}) {
                    IntrusivePtr<LODData> level = ccnew LODData();
                    level->addModel(models[i].get());
                    group->insertLOD(group->getLodCount(), level.get());
                }
                ccstd::vector<int> locked{1};
                group->lockLODLevels(locked);
                scene.addLODGroup(group.get());
                scene.update(2);
                CHECK(scene.isCulledByLod(&cam, models[0].get()) && !scene.isCulledByLod(&cam, models[3].get()));
            }
            auto *sky = pipeline->pipelineSceneData->getSkybox();
            if (test == "Sky") {
                CHECK(sky && !sky->getModel());
                prepare(6);
                sky->_model = models[6];
                sky->_enabled = true;
                cam.setClearFlag(static_cast<gfx::ClearFlagBit>(Camera::SKYBOX_FLAG));
            }

            // Reject before entering the executor. Never retry a destroyed resource.
            Reason expected = candidate ? Reason::Candidate : maintain ? Reason::Maintain : Reason::Verify;
            bool refuse = false;
            auto reject = [&](Reason why) { refuse = true; expected = why; };
            // Rebind after registration. Visibility and sorting may use different nodes.
            // Example: Candidate Excluded DirtyTransform exercises the drawable special.
            IntrusivePtr<Node> sortNode;
            const unsigned subject = test == "Sky" ? 6U : test == "Excluded" ? 1U : 0U;
            if (!sortCase.empty()) {
                CHECK(!off && (test == "Default" || test == "Excluded" || test == "Sky" || test == "NoNode"));
                auto &model = *models[subject];
                const bool boxed = sortCase == "BoxNull" || sortCase == "BoxDirty";
                const bool missing = sortCase == "NullTransform" || sortCase == "BoxNull";
                const bool dirty = sortCase == "DirtyTransform" || sortCase == "BoxDirty";
                CHECK(missing || dirty || sortCase == "CleanTransform" || sortCase == "SameTransform");
                cam.setForward({1.F, 0.F, 0.F});
                if (boxed) {
                    IntrusivePtr<geometry::AABB> box = ccnew geometry::AABB();
                    box->setCenter(40.F, 0.F, 0.F);
                    box->setHalfExtents(1.F, 1.F, 1.F);
                    model.setWorldBounds(box.get());
                }
                if (missing) {
                    model.setTransform(nullptr);
                } else if (sortCase != "SameTransform") {
                    sortNode = ccnew Node("sort");
                    sortNode->setPosition(subject == 6 ? 5.F : 50.F, 0.F, 0.F);
                    if (!dirty) sortNode->updateWorldTransform();
                    CHECK(sortNode->isTransformDirty() == dirty);
                    model.setTransform(sortNode.get());
                }
                if (!boxed && test != "NoNode" && (missing || dirty)) reject(Reason::InvalidScene);
            }
            auto *a = models[0]->getSubModels()[0].get();
            if (off || test == "Stop" || test == "Thread") reject(Reason::Inactive);
            if (test == "Stop") {
                SceneInstances::stop();
                CHECK(!gate::decideAtBootstrap(cfg, peer));
            }
            if (test == "Alias") {
                pipeline->addExternalTexture("alias", targets[0].get(), ResourceFlags::COLOR_ATTACHMENT);
                views[1].colorTarget = "alias";
                reject(Reason::InvalidTarget);
            }
            if (test == "BadTarget") { views[1].colorTarget = "missing"; reject(Reason::InvalidTarget); }
            if (test == "Null") { views[0].camera = nullptr; reject(Reason::InvalidScene); }
            if (test == "Zero") { count = 0; reject(Reason::InvalidScene); }
            if (test == "Four") { count = 4; reject(Reason::InvalidScene); }
            if (test == "Detached") { scene.removeCamera(&cam); reject(Reason::InvalidScene); }
            if (test == "Hook") { pipeline->custom.renderQueues.emplace("foreign", nullptr); reject(Reason::CustomWork); }
            if (test == "Dirty") { nodes[0]->setPosition(99, 0, 0); reject(Reason::InvalidScene); }
            if (test == "DeadIA") { a->getInputAssembler()->destroy(); reject(Reason::InvalidScene); }
            if (test == "DeadSet") { a->getDescriptorSet()->destroy(); reject(Reason::InvalidScene); }
            if (test == "DeadMaterialSet") { ps->getDescriptorSet()->destroy(); reject(Reason::InvalidScene); }
            if (test == "DeadPass") { ps->destroy(); reject(Reason::InvalidScene); }
            if (test == "DeadShader") { a->getShader(0)->destroy(); reject(Reason::InvalidScene); }
            if (test == "DeadTexture") { targets[0]->destroy(); reject(Reason::InvalidTarget); }
            auto &context = pipeline->nativeContext.sceneCulling;
            const auto metrics = [&]() {
                auto *state = SceneInstances::current(scene);
                return state ? state->metrics() : SceneInstances::Metrics{};
            };
            const unsigned runs = test == "Replay" ? 3 : 1;
            for (unsigned step = 0; step < runs; ++step) {
                if (step) {
                    baseline::beginFrame(601 + step);
                    cam.setVisibility(step == 1 ? 1 : 5);
                }
                auto start = metrics();
                CameraDispatch r;
                auto execute = [&] { r = PassEntry::execute(*pipeline, scene, views, count); };
                if (test == "Thread") {
                    std::thread worker(execute);
                    worker.join();
                } else {
                    execute();
                }
                auto end = metrics();
                if (sortNode) {
                    CHECK(sortNode->isTransformDirty() == (sortCase == "DirtyTransform" || sortCase == "BoxDirty"));
                }
                printf("DISPATCH %u executed=%d aborted=%d reason=%u old=%u compared=%u selected=%u rejected=%u queues=%u recordings=%u\n",
                       step, int(r.executed), int(r.aborted), unsigned(r.reason), r.oldScans, r.compared, r.selected, r.rejected, r.queues, r.recordings);
                printf("SYNC %u requests=%llu batches=%llu inspected=%llu changed=%llu written=%llu copied=%llu\n",
                       step, end.requests-start.requests, end.batches-start.batches, end.inspected-start.inspected,
                       end.changed-start.changed, end.bytes-start.bytes, end.copied-start.copied);
                baseline::endFrame();
                CHECK(!pipeline->renderGraph.num_vertices() && !context.numRenderQueues && !context.numFrustumCulling);
                CHECK(!r.aborted && r.executed == !refuse && r.reason == expected);
                CHECK(!r.rejected && r.queues == (refuse ? 0 : unique) && r.recordings == (refuse ? 0 : count));
                CHECK(r.oldScans == (!refuse && !candidate ? unique : 0));
                CHECK(r.selected == (!refuse && candidate ? unique : 0));
                CHECK(r.compared == (!refuse && !candidate && !maintain ? unique : 0));
                const unsigned batches = refuse ? 0 : maintain ? 1 : unique;
                const unsigned rows = cycle ? 4 : abc ? 3 : 2;
                CHECK(end.batches-start.batches == batches && end.inspected-start.inspected == rows*batches);
                CHECK(end.bytes-start.bytes == (step || refuse ? 0 : 33*rows));
                CHECK(end.copied-start.copied == (candidate || maintain ? 0 : 48*rows*batches));
            }
            if (group) scene.removeLODGroup(group.get());
            if (!sortCase.empty()) models[subject]->setTransform(nodes[subject].get());
            if (test == "Sky") { sky->_enabled = false; sky->_model = nullptr; }
            if (test == "NoNode") models[0]->setNode(nodes[0].get());
            for (auto &camera : cameras) {
                if (camera->getScene()) scene.removeCamera(camera.get());
            }
            for (auto &m : models) if (m && m->getScene()) scene.removeModel(m.get());
            if (SceneInstances::active()) SceneInstances::stop();
            for (auto &m : models) if (m) m->destroy();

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
