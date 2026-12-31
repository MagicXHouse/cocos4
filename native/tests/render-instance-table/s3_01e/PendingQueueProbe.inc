// Isolated QA driver only. External counters never hold a reference to a queue object.
namespace evidence {
unsigned issued{}, occurrence{}, deadM{}, deadS{}, callbacks{};
const void* labelA{};
const void* labelC{};
const void* labelT{};
const void* dyingModel{};
const void* dyingSub{};
[[noreturn]] void finish(int code) { std::fflush(nullptr); std::_Exit(code); }
void destroyed(const void* base) {
    if(base==dyingModel){++deadM;dyingModel=nullptr;}
    if(base==dyingSub){++deadS;dyingSub=nullptr;}
}
void begin(unsigned frame,unsigned node,unsigned queue) {
    fprintf(stderr,"INTERVAL start frame=%u node=%u occurrence=%u queue=%u offset=%u\n",frame,node,++occurrence,queue,issued);
}
void end() {fprintf(stderr,"INTERVAL end occurrence=%u offset=%u\n",occurrence,issued);}
void drew(const void* sub,unsigned pass,bool transparent) {
    const char tag=sub==labelA?'A':sub==labelC?'C':sub==labelT?'T':'?';
    fprintf(stderr,"ISSUED occurrence=%u index=%u sub=%c pass=%u blend=%d\n",occurrence,issued++,tag,pass,int(transparent));
}
struct Window final : cc::render::CustomRenderQueue {
    cc::render::NativePipeline* native{};
    RenderScene* source{};
    Model* victim{};
    InstanceTable::Handle ticket{};
    unsigned parent{},child{};
    bool closing{},off{};
    void beginRenderQueue(const cc::render::CustomRenderGraphContext&,cc::render::RenderGraphVertex v) override {
        auto& ctx=native->nativeContext.sceneCulling;
        if(++callbacks!=1||v!=parent||!native->renderGraph.holds<cc::render::Scene_>(child)
            ||ctx.renderQueueQueryIndex.count(child)!=1||issued!=4||occurrence!=2)finish(80);
        const auto& ids=ctx.renderQueueQueryIndex.at(child);
        const auto idx=ids.renderQueueTarget.value;
        const auto& pending=ctx.renderQueues.at(idx).transparentQueue.instances;
        const auto* row=victim->getSubModels()[0].get();
        unsigned found=0,slot=UINT32_MAX;
        for(unsigned i=0;i<pending.size();++i){
            if(pending[i].subModel==row&&pending[i].passIndex==0){++found;slot=i;}
        }
        const auto* registry=SceneInstances::current(*source);
        const bool valid=off?!SceneInstances::active():registry&&registry->contains(ticket);
        const auto rm=victim->getRefCount(),rs=row->getRefCount();
        fprintf(stderr,"PENDING parent=%u child=%u result=%u target=%u slot=%u count=%zu occurrences=%u valid=%d off=%d refs=%u,%u\n",
                parent,child,ids.frustumCulledResultID.value,idx,slot,pending.size(),found,int(valid),int(off),rm,rs);
        if(!valid||found!=1||pending.size()!=3||rm!=(closing?1U:2U)||rs!=1||source->getModels().size()!=4||
           deadM||deadS||ids.frustumCulledResultID.value!=0||idx!=0)finish(81);
        dyingModel=static_cast<const RefCounted*>(victim);
        dyingSub=static_cast<const RefCounted*>(row);
        // The negative leg will never access a queue element, Model or SubModel below here.
        source->removeModel(victim);
        const auto* state=SceneInstances::current(*source);
        const bool detached=off?!SceneInstances::active():state&&!state->contains(ticket);
        const auto n=source->getModels().size(),waiting=pending.size();
        fprintf(stderr,"REMOVED detached=%d death=%u,%u scene=%zu pending=%zu last=%d\n",
                int(detached),deadM,deadS,n,waiting,int(closing));
        if(!detached||n!=3||waiting!=3||deadM!=unsigned(closing)||deadS!=unsigned(closing))finish(82);
        if(closing)finish(73);
    }
    void endRenderQueue(const cc::render::CustomRenderGraphContext&,cc::render::RenderGraphVertex) override {}
};
} // namespace evidence
