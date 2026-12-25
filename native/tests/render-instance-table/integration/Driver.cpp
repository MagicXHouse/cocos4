#include <limits>
#include <chrono>
#include <memory>
#include "bindings/jswrapper/SeApi.h"
// Isolated Windows app fixture. Linked only by the integration test project.
#include "3d/misc/CreateMesh.h"
#include "3d/assets/Mesh.h"
#include "core/Root.h"
#include "core/assets/Material.h"
#include "core/builtin/BuiltinResMgr.h"
#include "core/scene-graph/Node.h"
#include "engine/EngineEvents.h"
#include "primitive/Box.h"
#include "scene/Camera.h"
#include "scene/Model.h"
#include "scene/Octree.h"
#include "scene/RenderScene.h"
#include "scene/SubModel.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if CC_USE_RENDER_INSTANCE_TABLE
#include "scene/instance-table/SceneInstances.h"
#endif
#include <string>
#include <windows.h>
#include <psapi.h>
#include <vector>

#if CC_USE_RENDER_INSTANCE_TABLE
using namespace cc::scene;
using State = instanceTableStartup::State;
auto fixtureStatus() -> decltype(&instanceTableStartup::status) { return &instanceTableStartup::status; }
#endif

namespace {
const char *testCase() { return std::getenv("S2_CASE"); }
bool isCase(const char *value) {return std::strcmp(testCase(),value)==0;}
bool wanted() {return std::strcmp(std::getenv("S2_MODE"), "Off")!=0;}

bool active() {
#if CC_USE_RENDER_INSTANCE_TABLE
    return SceneInstances::active();
#else
    return false;
#endif
}

using namespace cc;
using scene::Model;
using scene::RenderScene;

void require(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "S2 FAIL %s\n", message);
        std::fflush(stderr);
        std::_Exit(41);
    }
}

struct Fixture {
    IntrusivePtr<Mesh> boxMesh;
    Material *mat{nullptr};
    explicit Fixture(Material *material) : boxMesh(MeshUtils::createMesh(box(IBoxOptions{}), nullptr, ICreateMeshOptions{true})), mat(material) {
        require(mat && mat->getPasses() && !mat->getPasses()->empty(), "material");
        require(boxMesh->getRenderingSubMeshes().size() == 1U, "one active box primitive");
    }

    IntrusivePtr<Model> make(const char *name) {
        IntrusivePtr<Node> node = ccnew Node(name);
        node->setLayer(1U << 30);
        IntrusivePtr<Model> model = ccnew Model();
        model->initialize();
        model->setNode(node.get());
        model->setTransform(node.get());
        model->createBoundingShape(Vec3(-0.5F,-0.5F,-0.5F), Vec3(0.5F,0.5F,0.5F));
        auto *primitive = boxMesh->getRenderingSubMeshes()[0].get();
        model->initSubModel(0, primitive, mat);
        model->updateTransform(1);
        const auto &parts = model->getSubModels();
        require(parts.size() == 1 && parts[0] && parts[0]->getSubMesh() == primitive && parts[0]->getPasses()
            && !parts[0]->getPasses()->empty() && model->getScene() == nullptr, "built model");
        return model;
    }
};

struct Actor {
    IntrusivePtr<Model> model;
    Fixture &fixture;
    const char *name;
    uint64_t lease;
    uint64_t build{1};
    bool excluded;
#if CC_USE_RENDER_INSTANCE_TABLE
    Registration current{};
#endif
    Actor(Fixture &fx, const char *n, uint64_t id, bool other = false)
    : model(fx.make(n)), fixture(fx), name(n), lease(id), excluded(other) {}
    Model *get() const {return model.get();}
#if CC_USE_RENDER_INSTANCE_TABLE
    InstanceBuild proof() const {
        return {excluded ? InstanceBuild::Source::DirectGeometry : InstanceBuild::Source::MeshRenderer,
                get(), model->getNode(), fixture.boxMesh.get(), lease, build};
    }
#endif
    void add(RenderScene *s) {
#if CC_USE_RENDER_INSTANCE_TABLE
        if (active()) {
            InstanceAction step(*s, *model, InstanceAction::Intent::Attach);
            step.attach(*s, *model, proof());
            require(step.finish(true, current), "attach finish");
            const auto *state = SceneInstances::current(*s);
            require(state && state->contains(current.handle) != excluded, "identity presence");
        } else
#endif
        s->addModel(get());
        require(s->getModels().back().get()==get() && model->getScene()==s, "original attach");
    }
    void remove(RenderScene *s) {
#if CC_USE_RENDER_INSTANCE_TABLE
        if (active()) {
            const auto old = current;
            InstanceAction step(*s, *model, InstanceAction::Intent::Detach, current);
            step.detach(*s, *model);
            require(step.finish(true, current), "detach finish");
            const auto *state = SceneInstances::current(*s);
            require(state && !state->contains(old.handle), "retirement");
        } else
#endif
        s->removeModel(get());
        require(model->getScene()==nullptr, "original detach");
    }
};

void checkList(RenderScene *scene, const char *expected) {
    std::string actual;
    for (const auto &m:scene->getModels()) {
        require(m && m->getNode() && m->getScene()==scene, "member");
        actual+=m->getNode()->getName().c_str();
    }
    std::fprintf(stderr, "S2 LIST scene=%s models=[%s]\n", scene->getName().c_str(),actual.c_str());
    require(actual == expected, "order");
}

void life(Root &root, Fixture &fx) {
    auto *s = root.createScene({"S"});
    auto *t = root.createScene({"T"});
    Actor a(fx,"A",1), x(fx,"X",2,true), b(fx,"B",3), c(fx,"C",4), d(fx,"D",5), e(fx,"E",6);
    a.add(s);
    s->activate();
    t->activate();
    x.add(s);
    b.add(s);
    c.add(s);
    d.add(s);
    checkList(s,"AXBCD");
#if CC_USE_RENDER_INSTANCE_TABLE
    const auto *state=SceneInstances::current(*s);
    const auto oldB=b.current.handle;
    const auto oldA=a.current.handle;
    if(active()) {
        require(state && !state->handle(1).tableId && state->kind(1)==SceneInstances::Kind::Excluded,"excluded X");
        require(state->metrics().inspected==0 && state->metrics().commits==4,"no camera");
    }
#endif
    b.remove(s);
    checkList(s,"AXCD");
    e.add(s);
    checkList(s,"AXCDE");
#if CC_USE_RENDER_INSTANCE_TABLE
    if (wanted()) {
        require(state && state->metrics().shifts==18 && state->metrics().additionalComparisons==0, "single lookup");
        require(!state->contains(oldB) && state->handle(4).slot==oldB.slot &&
                state->handle(4).generation!=oldB.generation && state->handle(3).slot==d.current.handle.slot, "hole and reuse");
        require(SceneInstances::sample(*s) && state->metrics().bytes==132, "first dense fill");
        require(SceneInstances::sample(*s,true) && state->metrics().requests==2 && state->metrics().batches==1, "stable batch");
    }
#endif
    x.remove(s); checkList(s,"ACDE");
    a.remove(s); checkList(s,"CDE");
    a.add(t); checkList(t,"A");
    s->removeModel(a.get());
    checkList(t,"A");checkList(s,"CDE");
#if CC_USE_RENDER_INSTANCE_TABLE
    if(wanted()) {
        const auto *other=SceneInstances::current(*t);
        require(other && state->lifetime()!=other->lifetime() && !other->contains(oldA) && !state->contains(oldA) &&
                a.current.handle.slot==oldA.slot && other->contains(a.current.handle),"separate worlds");
    }
#endif
    c.remove(s); d.remove(s); e.remove(s);
    checkList(s,"");
    a.remove(t);
    a.add(s); x.add(s); b.add(s); c.add(t);
    checkList(s,"AXB");checkList(t,"C");
    s->removeModels();
    checkList(s,"");
    for(auto *p:{&a,&x,&b})require(!p->get()->getScene() && !p->get()->isInited(),"bulk");
    t->removeModel(c.get());
    checkList(t,"");
    c.add(t); checkList(t,"C");
    root.destroyScene(s);
    root.destroyScene(t);
    require(wanted()==active(),"preserve T");
    for(int i=0;i<12;++i) {
        auto *u=root.createScene({"U"});
        Actor test(fx,"Z",100+i);
        test.add(u);
        root.destroyScene(u);
        require(test.get()->getScene()==nullptr && !test.get()->isInited(),"repeated cleanup");
    }
    require(wanted()==active(),"cycles");
    std::fprintf(stderr,"S2 LIFE reused=1 shifts=18 cleanup=12\n");
}

void columns(Root &root, Fixture &fx) {
    auto *s=root.createScene({"columns"});
    s->activate();
    Actor a(fx,"A",10), x(fx,"X",11,true), b(fx,"B",12), c(fx,"C",13),d(fx,"D",14);
    for(auto *p:{&a,&x,&b,&c,&d})p->add(s);
    b.remove(s);
    checkList(s,"AXCD");
    IntrusivePtr<Node> parent=ccnew Node("P");
    c.get()->getNode()->setParent(parent.get());
    d.get()->getNode()->setParent(parent.get());
    for(auto *p:{&a,&c,&d}) {
        p->get()->setEnabled(true);
        p->get()->setCastShadow(false);
        p->get()->setVisFlags(static_cast<Layers::Enum>(0));
        p->get()->updateTransform(1);
    }
    auto step=[s](const char *name, unsigned changed, unsigned bytes){
#if CC_USE_RENDER_INSTANCE_TABLE
        if(wanted()) {
            const auto *state=SceneInstances::current(*s);
            require(state!=nullptr,"not running");
            const auto before=state->metrics();
            require(SceneInstances::sample(*s), "fill");
            const auto after=state->metrics();
            std::fprintf(stderr,"S2 WRITE %s checked=%llu changed=%llu bytes=%llu copied=%llu\n",name,
                after.inspected-before.inspected,after.changed-before.changed,after.bytes-before.bytes,after.copied-before.copied);
            require(after.inspected-before.inspected==3 && after.changed-before.changed==changed && after.bytes-before.bytes==bytes,name);
        }
#endif
    };
    step("ADC",3,99);
    step("stable",0,0);
    auto *m=a.get();
    auto *n=m->getNode();
    const auto layer=n->getLayer();
    n->setLayer(layer^8); n->setLayer(layer);step("restore",0,0);
    n->setLayer(4);step("layer",1,4);
    m->setVisFlags(static_cast<Layers::Enum>(2));step("vis",1,4);
    m->setEnabled(false);m->setCastShadow(true);step("flags",1,1);
    m->setEnabled(true);step("enabled",1,1);
    n->setPosition(5,0,0);step("before-transform",0,0);
    m->updateTransform(2);step("moved",1,24);
    parent->setPosition(11,4,0);
    for(auto *p:{&c,&d})p->get()->updateTransform(3);
    step("parent",2,48);
    m->getWorldBounds()->center.x=101;step("box-write",1,24);
    IntrusivePtr<geometry::AABB> stored=m->getWorldBounds();
    m->setWorldBounds(nullptr);step("no-box",1,25);
    m->setNode(nullptr);step("no-node",1,5);
    m->setNode(n);m->setWorldBounds(stored.get());step("restored",1,29);
    for(auto *p:{&c,&d})p->get()->getNode()->setParent(nullptr);
    root.destroyScene(s);
    require(wanted()==active(),"columns end");
}

void releaseRoot(Root &root, Fixture &fx) {
    for(int mode=0;mode<3;++mode) {
        auto *s = root.createScene({"release"});
        Actor a(fx,"A",20), b(fx,"B",21);
        a.add(s);
        if(mode!=0) b.add(s);
        auto *raw=a.get();
        if(mode!=2)a.model=nullptr;
        std::fprintf(stderr,"S2 SOLE mode=%d refs=%u\n",mode,raw->getRefCount());
        require(raw->getRefCount()==(mode==2 ? 2 : 1),"ownership");
        s->removeModel(raw);
        checkList(s,mode==0?"":"B");
        if(mode==2){
            require(a.get()->getRefCount()==1,"owned");
            a.model=nullptr;
        }
#if CC_USE_RENDER_INSTANCE_TABLE
        if(wanted() && mode!=0)require(SceneInstances::current(*s)->contains(b.current.handle),"survivor");
#endif
        root.destroyScene(s);
        require(wanted()==active(),"release end");
    }
}

struct Views {
    IntrusivePtr<Material> material;
    static Material *createMaterial() {
        auto *m=ccnew Material();
        IMaterialInfo info;
        info.effectName="builtin-unlit";
        MacroRecord defs;
        defs["USE_INSTANCING"]=true;
        info.defines=IMaterialInfo::DefinesType(defs);
        m->initialize(info);
        return m;
    }
    Fixture fx;
    Actor a, c, b;
    RenderScene *s;
    scene::Camera *main;
    std::vector<IntrusivePtr<scene::Camera>> views;
    int step{};
#if CC_USE_RENDER_INSTANCE_TABLE
    SceneInstances::Metrics last{};
#endif
    void addCamera(const char *name,float x,float deg) {
        IntrusivePtr<Node> node=ccnew Node(name);
        node->setPosition(x,0.F,100.F);
        node->updateWorldTransform();
        IntrusivePtr<scene::Camera> cam=Root::getInstance()->createCamera();
        scene::ICameraInfo info{};
        info.name=name;
        info.projection=scene::CameraProjection::PERSPECTIVE;
        info.node=node.get();
        info.window=main->getWindow();
        info.priority=static_cast<uint32_t>(views.size()+1);
        require(cam->initialize(info),"camera init");
        cam->setFov(deg*0.01745329252F);
        cam->setNearClip(1);
        cam->setFarClip(500);
        cam->setVisibility(1U<<30);
        cam->setEnabled(true);
        s->addCamera(cam.get());
        views.push_back(cam);
    }
    explicit Views(RenderScene *scene):material(createMaterial()), fx(material.get()),a(fx,"A",31),c(fx,"C",32),b(fx,"B",33),s(scene),main(scene->getCameras().at(0).get()) {
        require(active()==wanted(),"views startup");
        main->setEnabled(false);
        for(auto *p:{&a,&c,&b}) {
            p->get()->setEnabled(true);
            p->get()->setDynamicBatching(true);
            p->get()->setVisFlags(static_cast<Layers::Enum>(0));
            p->get()->getNode()->setPosition(p==&a?10.F:(p==&b?20.F:1000.F),0,0);
            p->add(s);
        }
        checkList(s,"ACB");
        addCamera("Left",10,4);
        addCamera("Right",20,4);
        addCamera("Wide",15,12);
#if CC_USE_RENDER_INSTANCE_TABLE
        if(wanted())last=SceneInstances::current(*s)->metrics();
#endif
    }
    bool tick(){
        ++step;
#if CC_USE_RENDER_INSTANCE_TABLE
        if (wanted()){
            auto *state=SceneInstances::current(*s);
            require(state!=nullptr,"view state");
            auto stats=state->metrics();
            std::fprintf(stderr,"S2 VIEWS step=%d cameras=%llu batches=%llu inspected=%llu bytes=%llu\n",
                         step,stats.requests-last.requests,stats.batches-last.batches,stats.inspected-last.inspected,stats.bytes-last.bytes);
            require(stats.requests-last.requests==3 && stats.batches-last.batches==1 && stats.inspected-last.inspected==3,"three views one sample");
            last=stats;
        }
#endif
        if(step==2) {
            views[0]->setPriority(2);
            views[1]->setPriority(1);
        }
        if(step==4)b.get()->getNode()->setLayer(8);
        if(step<6)return false;
        main->setEnabled(true);
        for (auto &cam:views) {
            s->removeCamera(cam.get());
            cam->destroy();
        }
        for(auto *p:{&a,&c,&b}){
#if CC_USE_RENDER_INSTANCE_TABLE
            if(wanted()) {
                InstanceAction op(*s,*p->get(),InstanceAction::Intent::Recycle,p->current);
                op.detach(*s,*p->get());
                op.destroyModel(*p->get());
                require(op.finish(true,p->current),"recycle view");
            } else
#endif
            {
                s->removeModel(p->get());
                p->get()->destroy();
            }
        }
        checkList(s,"");
        require(active()==wanted(),"views cleanup");
        return true;
    }
};

Model *eventModel{};
struct Frames {
    Fixture fx;
    Actor a, b, c;
    RenderScene *s;
    int count{};
#if CC_USE_RENDER_INSTANCE_TABLE
    SceneInstances::Metrics last{};
#endif
    Frames(Material *material, RenderScene *scene)
    : fx(material), a(fx,"A",101), b(fx,"B",102), c(fx,"C",103), s(scene) {
        require(active()==wanted(), "camera startup");
        require(s && s->getModels().empty(), "P2 scene initially empty");
        for(auto *p : {&a,&b,&c}) {
            p->get()->setEnabled(true);
            p->get()->getNode()->setPosition(p==&a?-.6F:p==&b?.6F:10000.F,0,0);
            p->add(s);
        }
        checkList(s,"ABC");
        if(isCase("graphs")) {
            eventModel=a.get();
            Root::getInstance()->on<Root::BeforeCommit>([](Root *) {
                if (!eventModel)return;
                eventModel->getWorldBounds()->center.y=.22F;
                std::fprintf(stderr,"X BeforeCommit y=%.2f\n",eventModel->getWorldBounds()->center.y);
            });
            Root::getInstance()->on<Root::BeforeRender>([](Root *) {
                if (!eventModel)return;
                require(eventModel->getWorldBounds()->center.y==.22F,"commit order");
                eventModel->getWorldBounds()->center.y=.11F;
                std::fprintf(stderr,"X BeforeRender y=%.2f\n",eventModel->getWorldBounds()->center.y);
            });
        }
#if CC_USE_RENDER_INSTANCE_TABLE
        if(wanted()) last = SceneInstances::current(*s)->metrics();
#endif
    }
    bool tick() {
        ++count;
#if CC_USE_RENDER_INSTANCE_TABLE
        if (wanted()) {
            const auto *state = SceneInstances::current(*s);
            require(state && active(), "camera stopped");
            const auto now=state->metrics();
            std::fprintf(stderr,"S2 FRAME %d requests=%llu scans=%llu rows=%llu changes=%llu bytes=%llu copy=%llu reserved=%llu index=%llu live=%llu\n",count,
                now.requests-last.requests,now.batches-last.batches,now.inspected-last.inspected,now.changed-last.changed,
                now.bytes-last.bytes, now.copied-last.copied,now.columnsCapacity,now.indexCapacity,now.activeBytes);
            require(now.batches>last.batches && now.inspected-last.inspected==3*(now.batches-last.batches),"real camera query");
            if(isCase("graphs")) {
                require(now.batches-last.batches==4 && now.inspected-last.inspected==12, "three isolated graphs plus application graph");
                eventModel=nullptr;
            }
            else if(count==1) require(now.bytes-last.bytes==99,"camera first fill");
            else if(count<=101) require(now.bytes==last.bytes && now.changed==last.changed,"100 static frames");
            else if(count==102)require(now.bytes-last.bytes==24,"frame move");
            else if(count==103)require(now.bytes-last.bytes==4,"frame layer");
            last=now;
        }
#endif
        if(count==101) a.get()->getNode()->setPosition(.35F,2,0);
        if(count==102) b.get()->getNode()->setLayer(1U<<10);
        if(count<103 && !isCase("graphs"))return false;
        checkList(s,"ABC");
        for(auto *p:{&a,&b,&c}) {
#if CC_USE_RENDER_INSTANCE_TABLE
            if(wanted()) {
                InstanceAction op(*s,*p->get(),InstanceAction::Intent::Recycle,p->current);
                op.detach(*s,*p->get());
                op.destroyModel(*p->get());
                require(op.finish(true,p->current),"recycle");
            } else
#endif
            {
                s->removeModel(p->get());
                p->get()->destroy();
            }
        }
        checkList(s,"");
        require(active()==wanted(),"frame end");
        std::fprintf(stderr,"S2 CAMERA frames=%d\n",count);
        return true;
    }
};

void failures(Root &root, Fixture &fx) {
    auto *s=root.createScene({"S"});
    auto *u=root.createScene({"U"});
    auto *t=root.createScene({"T"});
    s->activate(); u->activate(); t->activate();
    Actor a(fx,"A",1), b(fx,"B",2), d(fx,"D",3), c(fx,"C",4);
    a.add(s);
    c.add(t);
    if(isCase("duplicate")||isCase("cross")){
        auto *other=isCase("cross")?t:s;
#if CC_USE_RENDER_INSTANCE_TABLE
        if (active()) {
            InstanceAction op(*other, *a.get(), InstanceAction::Intent::Attach);
            require(!active(),"refuse before attach");
            op.attach(*other,*a.get(),a.proof());
        } else
#endif
        other->addModel(a.get());
        checkList(other,isCase("cross")?"CA":"AA");
        s->removeModel(a.get()); // first entry, do not repair old ownership
        require(!a.get()->getScene() && other->getModels().back().get()==a.get(),"legacy conflict");
    } else if(isCase("destroy")) {
        c.get()->destroy();
        require(!c.get()->isInited() && c.get()->getScene()==t,"destroy keeps old scene");
    } else if(isCase("bareRoot")) {
        root.destroyModel(a.get());
        require(!a.get()->isInited() && !a.get()->getScene() && s->getModels().empty(),"root removes then destroys");
    } else if(isCase("sceneWrite")){
        a.get()->setScene(s);checkList(s,"A");
    } else if(isCase("bulkReuse")){
        s->removeModels();
        s->addModel(b.get());
        checkList(s,"B");
    } else if(isCase("tree")){
        require(s->getOctree()!=nullptr,"shared tree");
        s->getOctree()->setEnabled(true);
        require(!active() && s->getOctree()->isEnabled(),"stop with tree");
        s->getOctree()->setEnabled(false);
    } else if(isCase("meshWrite")){
        fx.boxMesh->destroyRenderingMesh();
        require(!active(),"stop on shared mesh invalidation");
    } else if(isCase("partWrite")){
        a.get()->getSubModels().front()->setSubMesh(fx.boxMesh->getRenderingSubMeshes().front().get());
    } else {
#if CC_USE_RENDER_INSTANCE_TABLE
        if(isCase("interrupted")) {
            InstanceAction op(*s,*a.get(),InstanceAction::Intent::Rebuild,a.current);
            require(op.live() && !SceneInstances::current(*s)->contains(a.current.handle),"pending revocation");
            root.destroyScene(s);
            s=nullptr;
            require(!op.live() && !op.finish(true,a.current),"late end");
        } else if(isCase("steal")) {
            InstanceAction op(*s,*a.get(),InstanceAction::Intent::Rebuild,a.current);
            require(op.live() && !SceneInstances::current(*s)->contains(a.current.handle),"pending");
            s->removeModel(a.get());
            require(!op.live() && s->getModels().empty(),"public removal");
            s->addModel(a.get());
            require(!op.finish(true,a.current),"old end");
            checkList(s,"A");
        } else if(isCase("wrongHandle")) {
            b.add(s);
            InstanceAction op(*s,*a.get(),InstanceAction::Intent::Detach,b.current);
            op.detach(*s,*a.get());
            require(!op.finish(true,a.current),"wrong handle");
            checkList(s,"B");
        } else if(isCase("notFinite")) {
            a.get()->getWorldBounds()->center.x=std::numeric_limits<float>::infinity();
            require(!SceneInstances::sample(*s),"invalid sample");
        } else {
            InstanceAction step(*s,*b.get(),InstanceAction::Intent::Attach);
            auto build=b.proof();
            if(isCase("badNode"))build.node=a.get()->getNode();
            step.attach(*s,*b.get(),build);
            require(!step.finish(!isCase("tail"),b.current),"failed action");
            checkList(s,"AB");
        }
#else
        require(false,"unsupported control input");
#endif
    }
    require(!active(),"global stop");
    d.add(u); checkList(u,"D");d.remove(u);
    auto *v=root.createScene({"V"});
    d.add(v);checkList(v,"D");
    require(!active(),"stays stopped");
    root.destroyScene(v);
    if(s)root.destroyScene(s);
    root.destroyScene(t);
    root.destroyScene(u);
    std::fprintf(stderr,"S2 STOP %s active=%u\n",testCase(),unsigned(active()));
}

void scale(Root &root, Fixture &fx) {
    using Clock=std::chrono::steady_clock;
    auto *s=root.createScene({"Scale"});
    s->activate();
    constexpr int N=5000;
    std::vector<std::unique_ptr<Actor>> actors;
    actors.reserve(N);
    IntrusivePtr<Node> parent=ccnew Node("Group");
    for(int i=0;i<N;++i) {
        actors.emplace_back(std::make_unique<Actor>(fx,"box",i+1));
        auto *model=actors.back()->get();
        model->setEnabled(true);
        if(i<100)model->getNode()->setParent(parent.get());
        model->updateTransform(1);
    }
    auto heap=[s](const char *when) {
        PROCESS_MEMORY_COUNTERS_EX pm{};
        pm.cb=sizeof(pm);
        require(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm),sizeof(pm))!=0,"private memory");
        HEAP_SUMMARY summary{};
        summary.cb=sizeof(summary);
        const bool ok=HeapSummary(GetProcessHeap(),0,&summary)!=0;
        std::fprintf(stderr,"S2 MEMORY %s count=%zu mainHeap=%llu heapOK=%d private=%llu peakCommit=%llu\n",
           when,s->getModels().size(),static_cast<uint64_t>(summary.cbAllocated),int(ok),
           static_cast<uint64_t>(pm.PrivateUsage),static_cast<uint64_t>(pm.PeakPagefileUsage));
    };
    heap("input");
    const auto begin=Clock::now();
    for(auto &actor:actors)actor->add(s);
    auto elapsed=[](Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();};
    std::fprintf(stderr,"S2 LOAD count=%d wallMs=%.6f\n",N,elapsed(begin));
    heap("full");
    auto sample=[&](const char *label,int repeats,unsigned changed,unsigned bytes) {
#if CC_USE_RENDER_INSTANCE_TABLE
        if (wanted()) {
            const auto *data=SceneInstances::current(*s);
            require(data && data->metrics().activeBytes==N*66,"all 5000 are active");
            const auto before=data->metrics();
            const auto start=Clock::now();
            for (int r=0;r<repeats;++r)require(SceneInstances::sample(*s),"sample 5000");
            const auto ms=elapsed(start);
            const auto after=data->metrics();
            std::fprintf(stderr,"S2 SCALE %s repeats=%d checked=%llu changed=%llu bytes=%llu copied=%llu columns=%llu mapping=%llu header=%zu scenePtr=%zu ms=%.6f\n",
                label,repeats,after.inspected-before.inspected,after.changed-before.changed,after.bytes-before.bytes,
                after.copied-before.copied,after.columnsCapacity,after.indexCapacity,sizeof(SceneInstances),sizeof(void *),ms);
            require(after.inspected-before.inspected==static_cast<uint64_t>(N*repeats) &&
                    after.changed-before.changed==changed && after.bytes-before.bytes==bytes,label);
        }
#endif
    };
    sample("initial",1,N,N*33);
    sample("stationary",100,0,0);
    auto *one=actors.back()->get();
    one->getNode()->setPosition(15.F,0,0);
    one->updateTransform(6);
    sample("single",1,1,24);
    parent->setPosition(12.F,0,0);
    for(int i=0;i<100;++i)actors[i]->get()->updateTransform(7);
    sample("parent",1,100,2400);
    const auto rebind=Clock::now();
    for(int i=0;i<100;++i)actors[i]->remove(s);
    for(int i=0;i<100;++i)actors[i]->add(s);
    std::fprintf(stderr,"S2 REFRESH changes=100 wallMs=%.6f\n",elapsed(rebind));
    sample("renewed",1,100,3300);
#if CC_USE_RENDER_INSTANCE_TABLE
    if (wanted()) {
        auto stats=SceneInstances::current(*s)->metrics();
        require(stats.commits==5100 && stats.revocations==100 && stats.shifts==4454550,"5000 churn");
        std::fprintf(stderr,"S2 CHURN registrations=%llu revocations=%llu shifts=%llu\n",stats.commits,stats.revocations,stats.shifts);
    }
#endif
    heap("after");
    for(int i=0;i<100;++i)actors[i]->get()->getNode()->setParent(nullptr);
    s->removeModels();
    require(active()==wanted() && s->getModels().empty(),"scale cleanup");
    heap("clear");
    root.destroyScene(s);
}
#if CC_USE_RENDER_INSTANCE_TABLE
void proofCases(Root &root, Fixture &fx) {
    auto *s=root.createScene({"S"});
    auto *t=root.createScene({"T"});
    auto *u=root.createScene({"U"});
    Actor a(fx,"A",1),b(fx,"B",2),c(fx,"C",3),d(fx,"D",4),x(fx,"X",5,true);
    d.add(u);
    const auto *state=SceneInstances::current(*s);
    require(state && SceneInstances::current(*u)->contains(d.current.handle),"initial other");
    std::fprintf(stderr,"S2 PROBE %s before\n",testCase());
    if(isCase("D03") || isCase("D03empty")) {
        if(isCase("D03"))x.add(s);
        else {
            IntrusivePtr<Model> m=ccnew Model();
            IntrusivePtr<Node> n=ccnew Node("Empty");
            m->initialize();m->setNode(n.get());m->setTransform(n.get());
            InstanceAction op(*s,*m,InstanceAction::Intent::Attach);
            op.attach(*s,*m,{InstanceBuild::Source::MeshRenderer,m.get(),n.get(),nullptr,5,1});
            require(op.finish(true,x.current) && !x.current.handle.tableId &&
                    state->kind(0)==SceneInstances::Kind::EmptyNull,"empty null");
            x.model=m;
        }
        a.add(s);
        x.remove(s);
        checkList(s,"A");
        require(state->kind(0)==SceneInstances::Kind::Static && state->handle(0).tableId==a.current.handle.tableId,"D03 first category");
    } else {
        a.add(s);
        if(isCase("D02") || isCase("D02same")){
            b.add(s);
            const auto old=b.current.handle;
            s->removeModel(b.get());
            auto &next=isCase("D02same")?b:c;
            next.add(s);
            require(next.current.handle.slot==old.slot && next.current.handle.generation!=old.generation,"D02 generation");
            require(!state->contains(old),"D02 stale");
        } else if (isCase("D04")){
            InstanceTable test;
            auto h=test.insert(c.get());
            require(h.tableId && test.contains(h),"D04 inserted");
            require(!test.eraseIfOwner(h,d.get()) && test.contains(h),"D04 mismatched owner");
            require(test.eraseIfOwner(h,c.get()),"D04 healthy pair");
        } else if(isCase("D05")){
            t->addModel(a.get());
            checkList(t,"A");
            require(!SceneInstances::current(*u),"D05 U live");
            s->removeModel(a.get());
        } else if(isCase("D06") || isCase("D06mid")){
            InstanceAction op(*s,*a.get(),InstanceAction::Intent::Rebind,a.current);
            op.detach(*s,*a.get());
            const bool doAdd=isCase("D06");
            if(doAdd)op.attach(*s,*a.get(),a.proof());
            checkList(s,doAdd?"A":"");
            require(op.live() && state->metrics().commits==(doAdd?2:1),"D06 prefix");
            require(!op.finish(false,a.current) && !active(),"D06 interrupted success");
        } else if(isCase("D07")){
            a.remove(s);
            s->addModel(a.get());
            checkList(s,"A");
            require(!SceneInstances::current(*s) && !active(),"D07 missing origin");
        } else if(isCase("D09")){
            IntrusivePtr<Node> held=a.get()->getNode();
            auto old=a.current;
            InstanceAction op(*s,*a.get(),InstanceAction::Intent::Rebuild,old);
            require(op.live() && !state->contains(old.handle) && state->kind(0)==SceneInstances::Kind::Revoked,"D09 pending");
            op.destroyModel(*a.get());
            auto *m=a.get();
            m->initialize();m->setNode(held.get());m->setTransform(held.get());
            m->initSubModel(0,fx.boxMesh->getRenderingSubMeshes().front().get(),fx.mat);
            require(op.live() && m->getScene()==s && state->kind(0)==SceneInstances::Kind::Revoked,"D09 same action");
            s->removeModel(m);
            require(!op.live() && !active(),"D09 public stole");
            s->addModel(m);
            checkList(s,"A");
            require(!op.finish(true,a.current),"late end");
        } else require(isCase("D01"),"unknown case");
    }
    root.destroyScene(s);
    root.destroyScene(t);
    root.destroyScene(u);
}
#endif
#if CC_USE_RENDER_INSTANCE_TABLE
void admission(Root &root, Fixture &fx) {
    auto *s = root.createScene({"admission"});
    s->activate();
    using Source = InstanceBuild::Source;
    using Kind = SceneInstances::Kind;
    const auto *state = SceneInstances::current(*s);
    require(state, "admission startup");
    const auto name = testCase() + 4; // adm-
    auto test = [name](const char *key) { return std::strcmp(name, key) == 0; };
    if (test("sources")) {
        unsigned lease = 1;
        for (auto source : {Source::DirectGeometry, Source::Terrain, Source::Particle, Source::UIMesh, Source::Skinned}) {
            Actor a(fx, "X", lease++);
            auto input = a.proof();
            input.source = source;
            InstanceAction op(*s, *a.get(), InstanceAction::Intent::Attach);
            op.attach(*s, *a.get(), input);
            require(op.finish(true, a.current) && state->kind(0) == Kind::Excluded && !a.current.handle.tableId,
                    "explicit exclusion");
            checkList(s,"X");
            a.remove(s);
        }
        require(state->metrics().commits == 0 && SceneInstances::sample(*s), "all excluded");
    } else if (test("mutate") || test("reset") || test("swap") || test("displaced")) {
        Actor a(fx, "A", 1), b(fx, "B", 2);
        a.add(s);
        b.add(s);
        if (test("displaced")) a.remove(s);
        if (test("mutate")) fx.boxMesh->setStruct(fx.boxMesh->getStruct());
        if (test("reset") || test("displaced")) fx.boxMesh->reset({});
        if (test("swap")) fx.boxMesh->getRenderingSubMeshes().front()->setSubMeshIdx(7U);
        require(!active() && !state->contains(b.current.handle), "shared stop");
        checkList(s,test("displaced") ? "B" : "AB");
    } else {
        IntrusivePtr<Mesh> resource = ccnew Mesh();
        IntrusivePtr<Node> node = ccnew Node("A");
        IntrusivePtr<Model> m = ccnew Model();
        m->initialize();
        m->setNode(node.get());
        m->setTransform(node.get());
        bool two = test("two") || test("wrong") || test("short") || test("hole");
        if (two) {
            auto input = fx.boxMesh->getStruct();
            input.primitives.push_back(input.primitives.front());
            resource->setStruct(input);
            resource->setData(fx.boxMesh->getData());
        } else if (!test("missing")) {
            if (test("skipped")) {
                Mesh::IStruct desc{};
                desc.primitives.emplace_back();
                resource->setStruct(desc);
            }
            resource->setData(Uint8Array(4U));
        }
        resource->initialize();
        auto &parts=resource->getRenderingSubMeshes();
        require(parts.size()==(two?2:0), "real primitive count");
        if (two) {
            if (!test("hole")) m->initSubModel(0,parts[test("wrong") ? 1 : 0].get(),fx.mat);
            if (!test("short")) m->initSubModel(1,parts[test("wrong") ? 0 : 1].get(),fx.mat);
        }
        const bool valid = test("zero") || test("two") || test("zero-reset");
        const InstanceBuild proof{Source::MeshRenderer,m.get(),node.get(),resource.get(),1,1};
        InstanceAction op(*s, *m, InstanceAction::Intent::Attach);
        op.attach(*s,*m,proof);
        Registration r;
        require(op.finish(true,r)==valid && active()==valid,"admission decision");
        checkList(s,"A");
        if (valid) {
            require(state->kind(0)==(two ? Kind::Static : Kind::EmptyZero), "admission kind");
            require(SceneInstances::sample(*s) && state->metrics().commits==unsigned(two), "one row per registration");
            if (test("zero-reset")) {
                resource->reset({});
                require(!active(),"reset with old empty output");
            }
        }
        root.destroyScene(s);
        std::fprintf(stderr,"S2 ADMISSION %s valid=%d active=%d\n",name,int(valid),int(active()));
        return;
    }
    root.destroyScene(s);
    std::fprintf(stderr,"S2 ADMISSION %s active=%d\n",name,int(active()));
}
#endif

void runScene(Root &root, Fixture &fixture) {
    require(active()==wanted(), "startup state");
    if(isCase("scale"))return scale(root,fixture);
#if CC_USE_RENDER_INSTANCE_TABLE
    if (std::strncmp(testCase(), "adm-", 4) == 0) return admission(root, fixture);
    if(testCase()[0]=='D')return proofCases(root,fixture);
#endif
    if(isCase("life"))return life(root,fixture);
    if(isCase("columns"))return columns(root,fixture);
    if(isCase("release"))return releaseRoot(root,fixture);
    if(!isCase("unknown") && !isCase("smoke"))return failures(root,fixture);
    auto *s = root.createScene({"S"});
    require(s && s->getModels().empty(), "fresh scene");
    s->activate();
    require(!s->getOctree() || !s->getOctree()->isEnabled(), "octree disabled");
    Actor a(fixture,"A",1);
    a.add(s); checkList(s,"A");
    a.remove(s); checkList(s,"");
    if (isCase("unknown")) {
        s->addModel(a.get());
        require(!active(), "unknown must stop");
        checkList(s,"A");
    } else {
        a.add(s);
        checkList(s,"A");
#if CC_USE_RENDER_INSTANCE_TABLE
        if (wanted()) {
            const auto *state=SceneInstances::current(*s);
            require(state && state->metrics().commits==2 && state->metrics().revocations==1 &&
                    a.current.handle.generation==2 && state->contains(a.current.handle), "rebind identity");
            require(SceneInstances::sample(*s) && state->metrics().bytes==33, "first write");
            require(SceneInstances::sample(*s) && state->metrics().bytes==33, "stable");
            std::fprintf(stderr,"S2 STATS registered=2 revoked=1 current-gen=2 writes=33 checked=2\n");
        }
#endif
    }
    root.destroyScene(s);
    require(active()==(wanted() && !isCase("unknown")), "after destroy");
}
} // namespace

void installInstanceFixture() {
    static cc::events::AfterTick::Listener listener;
    listener.bind([](){
        static int tick = 0;
        static bool ran = false;
        if (ran) return;
        auto *root = cc::Root::getInstance();
        ++tick;
        if (!root || !root->getPipeline() || root->getScenes().empty() || root->getScenes().front()->getCameras().empty()) return;
        auto *mat=cc::BuiltinResMgr::getInstance()->get<cc::Material>("missing-material");
        if (!mat) return;
        const se::AutoHandleScope scope;
        if(isCase("views")){
            static Views *views{};
            if(!views){
                views=new Views(root->getScenes().front().get());
                return;
            }
            if(!views->tick())return;
            delete views;
            views=nullptr;
            ran=true;
            std::fprintf(stderr,"S2 PASS\n");
            std::fflush(stderr);
            return;
        }
        if(isCase("frames")||isCase("graphs")){
            static Frames *frames{};
            if(!frames){
                frames=new Frames(mat,root->getScenes().front().get());
                return;
            }
            if(!frames->tick())return;
            delete frames;
            frames=nullptr;
            ran=true;
            std::fprintf(stderr,"S2 PASS\n");
            std::fflush(stderr);
            return;
        }
        ran=true;
        std::fprintf(stderr,"S2 READY tick=%d scenes=%zu cameras=%zu\n", tick,root->getScenes().size(),root->getScenes().front()->getCameras().size());
        Fixture fixture(mat);
        runScene(*root,fixture);
        std::fprintf(stderr,"S2 PASS\n");
        std::fflush(stderr);
    });
}
