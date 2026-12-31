// Independent Windows x64 C++17 test. A ticket copy is only used for
// deliberate stale probes. The consumer commits values (no pointers/rows).
#include "scene/instance-table/ScenePreparation.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>
namespace cc::scene {
struct InstanceTableTest {
    static uint64_t id(const InstanceTable &t) {return t._tableId;}
    static uint64_t batch(const InstanceTable &t) {return t._batch;}
    static uint64_t version(const InstanceTable &t) {return t._structureVersion;}
    static auto &states(InstanceTable &t){return t._states;}
    static auto &slots(InstanceTable &t){return t._slots;}
    static auto &back(InstanceTable &t){return t._rowToSlot;}
    static auto &layers(InstanceTable &t){return t._layers;}
    static auto &owners(InstanceTable &t){return t._owners;}
};
}
using T=cc::scene::InstanceTable;
using I=cc::scene::InstanceTableTest;
using P=cc::scene::ScenePreparation;
using K=P::Kind;
using H=T::Handle;
using Ticket=T::ReadTicket;
using D=T::Data;
using U=uint32_t;
using L=uint64_t;
constexpr L big=9007199254740993ULL;
static std::string label;
static unsigned checks{},cases{};
#define CHECK(x) do{++checks;if(!(x)){std::cerr<<"FIRST "<<label<<" line="<<__LINE__<<" expected "<<#x<<"\n";std::exit(1);}}while(false)
void start(const std::string &name){label=name;++cases;std::cout<<"CASE "<<cases<<" "<<name<<"\n";}
bool eq(H a,H b){return a.tableId==b.tableId&&a.slot==b.slot&&a.generation==b.generation;}
struct Counts{L requests{},batches{},inspected{},changed{},bytes{};};
struct Obj {char id{};D d{};};
struct Registration {char id;H h;L serial;K kind;};
// Frozen caller history uses stable fixture names, never borrowed addresses.
struct Frozen {
    L lifetime;
    H handle;
    L serial;
    U position;
    K kind;
    char owner;
};
using Ledger=std::vector<Frozen>;
Ledger snapshot(L life,const std::vector<Registration>& registry){
    Ledger result;
    result.reserve(registry.size());
    for (U i=0;i<registry.size();++i){
        const auto &a=registry[i];result.push_back({life,a.h,a.serial,i,a.kind,a.id});
    }
    return result;
}
void printId(const Frozen& i){
    std::cout<<i.position<<"/"<<i.owner<<"/"<<i.lifetime<<"/"<<unsigned(i.kind)<<"/"
             <<i.handle.tableId<<"/"<<i.handle.slot<<"/"<<i.handle.generation<<"/"<<i.serial;
}
// Only called after successful sampleForRead/endRead. No test name, success
// switch, fault tag, or expected output string is passed to the comparator.
U compareAndCommit(const Ledger& expected,const Ledger& staged,std::string &visible,unsigned& commits){
    std::string candidate;
    for(U i=0;i<expected.size()||i<staged.size();++i){
        if(i==expected.size()||i==staged.size()){
            std::cout<<"FIRST length at="<<i<<" expected="<<expected.size()<<" actual="<<staged.size()<<" commit=0\n";return i;
        }
        const auto &x=expected[i];const auto &y=staged[i];
        if(x.position!=i||y.position!=i||x.owner!=y.owner||x.lifetime!=y.lifetime||
           x.kind!=y.kind||!eq(x.handle,y.handle)||x.serial!=y.serial){
            std::cout<<"FIRST position="<<i<<" expected=";printId(x);
            std::cout<<" actual=";printId(y);std::cout<<" commit=0\n";return i;
        }
        candidate+=y.owner;
    }
    visible.swap(candidate);++commits;return UINT32_MAX;
}
struct View{
    std::vector<Obj*> members;
    mutable L reads{};
    size_t size()const noexcept{return members.size();}
    const Obj *operator[](size_t i)const noexcept{++reads;return members[i];}
};
Ticket publish(T &t){
    T::Preparation w;CHECK(t.beginPrepare(w));
    for(U i=0;i<w.rowCount();++i){
        auto *o=static_cast<const Obj*>(t.nextOwner(w));CHECK(o);
        CHECK(t.prepareRow(w,i,o,o->d));
    }
    const auto a=t.publishAndRead(w);CHECK(a.tableId);return a;
}
void reject(const T &t,Ticket a,H h,const void* p){
    U row=0x76543210U;
    CHECK(!t.resolveForRead(a,h,p,row));CHECK(row==0x76543210U);
}
void tickets(){
    Obj a{'A'},b{'B'},c{'C'};
    T t,other;
    start("zero, uninitialized, closed and table boundaries");
    CHECK(!t.hasReadRows({},0));reject(t,{},{},&a);
    auto empty=publish(t);CHECK(t.hasReadRows(empty,0));CHECK(!t.hasReadRows(empty,1));
    reject(t,empty,{},&a);CHECK(t.endRead(empty));CHECK(!t.hasReadRows(empty,0));
    const auto A=t.insert(&a),B=t.insert(&b),C=t.insert(&c),foreign=other.insert(&a);
    CHECK(A.tableId&&B.tableId&&C.tableId&&foreign.tableId!=A.tableId);
    reject(t,empty,A,&a);CHECK(t.eraseIfOwner(B,&b));
    const auto same=t.insert(&b);
    CHECK(same.slot==B.slot&&same.generation!=B.generation);
    auto w=publish(t),v=publish(other);
    U row=44;
    CHECK(t.resolveForRead(w,C,&c,row)&&row==1);CHECK(t.resolveForRead(w,same,&b,row)&&row==2);
    CHECK(t.hasReadRows(w,3));CHECK(!t.hasReadRows(w,UINT32_MAX));
    start("ticket, owner, slot, generation, bidirectional corruption; sentinel preserved");
    for(auto bad:{empty,v,Ticket{},Ticket{w.tableId+1,w.structureVersion,w.batch},
                  Ticket{w.tableId,w.structureVersion+1,w.batch},Ticket{w.tableId,w.structureVersion,w.batch+1}}){
        CHECK(!t.hasReadRows(bad,3));reject(t,bad,A,&a);CHECK(!t.endRead(bad));CHECK(t.hasReadRows(w,3));
    }
    for(auto bad:{H{},foreign,H{A.tableId,UINT32_MAX,A.generation},H{A.tableId,A.slot,0},H{A.tableId,A.slot,A.generation+1}})
        reject(t,w,bad,&a);
    reject(t,w,B,&b);reject(t,w,A,nullptr);reject(t,w,A,&c);
    auto &state=I::states(t)[0];auto saved=state;state=0;
    CHECK(t.hasReadRows(w,3));reject(t,w,A,&a);state=saved;
    auto &back=I::back(t)[0];back=C.slot;reject(t,w,A,&a);back=A.slot;
    auto &slot=I::slots(t)[A.slot];slot.row=1;reject(t,w,A,&a);slot.row=UINT32_MAX;reject(t,w,A,&a);slot.row=0;
    I::owners(t)[0]=&c;reject(t,w,A,&a);I::owners(t)[0]=&a;
    auto &layers=I::layers(t);auto old=layers.back();layers.pop_back();
    CHECK(!t.hasReadRows(w,3));reject(t,w,A,&a);layers.push_back(old);
    CHECK(t.resolveForRead(w,A,&a,row)&&row==0);
    CHECK(other.endRead(v));CHECK(t.endRead(w));reject(t,w,A,&a);CHECK(!t.endRead(w));
    auto next=publish(t);CHECK(next.batch==w.batch+1);reject(t,w,A,&a);CHECK(!t.endRead(w));
    CHECK(t.hasReadRows(next,3));CHECK(t.endRead(next));CHECK(t.close());reject(t,next,A,&a);
}
enum class Fault{None,Interrupt,Early,Replace,Reject,Nested,FieldBreak,FieldReject,BadBox,ChangeLast,CorruptNext};
struct Scene{
    P::Group &group;L life;
    P prep;T table;L id{};
    std::array<Obj,128> objects{};
    View owners;
    std::vector<K> kinds;
    std::vector<P::Key> keys;
    std::vector<Registration> authority;
    Counts stats;
    unsigned commits{};std::string visible;U first=UINT32_MAX;
    Scene(P::Group &g,L l):group(g),life(l),prep(g,l){}
    void add(char name,K kind=K::Static,L serial=0){
        auto &o=objects[static_cast<unsigned>(name)];o.id=name;
        o.d={{float(name),2,3,1,1,1},U(name),U(name+10),T::HasNode|T::HasBounds|T::Enabled};
        H h{};
        if(kind==K::Static){h=table.insert(&o);CHECK(h.tableId);id=h.tableId;}
        CHECK(prep.added(owners.size(),kind,&o,serial));
        owners.members.push_back(&o);keys.push_back({h.slot,h.generation});kinds.push_back(kind);
        authority.push_back({name,h,serial,kind});
    }
    void erase(size_t i){
        const auto old=authority.at(i);auto *o=owners.members[i];
        CHECK(prep.revoke(i,old.kind,o,&old.serial));
        if(old.kind==K::Static)CHECK(table.eraseIfOwner(old.h,o));
        owners.members.erase(owners.members.begin()+i);keys.erase(keys.begin()+i);
        kinds.erase(kinds.begin()+i);authority.erase(authority.begin()+i);
    }
    void mixed(){
        add('A');add('X',K::EmptyNull,big);add('B');add('C');add('D');
        auto B=authority[2].h;erase(2);add('E');H E=authority[4].h;
        CHECK(B.slot==E.slot&&B.generation!=E.generation&&!table.contains(B));
    }
    bool sample(bool reuse,unsigned expected){
        unsigned call=0;
        auto ok=prep.sample(table,id,owners,keys,kinds,reuse,
            [](const Obj *o,D &d)noexcept{d=o->d;return true;},
            [&](const Ticket &a,U count)noexcept{++call;return table.hasReadRows(a,count);},stats);
        CHECK(call==expected);return ok;
    }
    // Dense order is supplied by the independent ledger, never discovered
    // through a production iterator. Compare every emitted position in-ticket.
    bool visit(const std::string &order,const std::string &dense,Fault fault=Fault::None,
               unsigned at=0,unsigned expectedCalls=UINT32_MAX,L requested=0,const Ledger *locked=nullptr){
        const auto expected=locked?*locked:snapshot(life,authority);
        Ledger captures(owners.size());const auto startCommits=commits;
        const auto before=I::batch(table),done=stats.batches;
        const auto prior=visible;const auto n=owners.size();
        unsigned called=0,fields=0;
        std::string stage(n,'?'),seq;seq.reserve(n);
        Ticket replacement{};
        const auto field=[&](const Obj *o,D &d)noexcept{
            d=o->d;
            if(fields++==at){
                if(fault==Fault::FieldBreak)group.interrupt();
                if(fault==Fault::FieldReject)return false;
                if(fault==Fault::BadBox)d.bounds.halfX=std::numeric_limits<float>::infinity();
                if(fault==Fault::ChangeLast)keys.back().generation++;
            }
            return true;
        };
        const auto consume=[&](const Ticket &a,const P::Identity &v)noexcept{
            CHECK(table.isBusy()&&a.tableId==I::id(table)&&a.batch==before+1);
            CHECK(v.position<n&&v.lifetime==life&&stage[v.position]=='?');
            auto *o=owners.members[v.position];seq+=o->id;stage[v.position]=o->id;
            CHECK(called<dense.size()&&dense[called]==o->id);
            CHECK(v.kind==kinds[v.position]);
            captures[v.position]={v.lifetime,v.handle,v.specialSerial,v.position,v.kind,o->id};
            const auto &reg=authority.at([&](){
                size_t slot=0;
                while(slot<authority.size() && authority[slot].id!=o->id)++slot;
                return slot;
            }());
            CHECK(reg.id==o->id&&reg.kind==v.kind&&reg.serial==v.specialSerial&&eq(v.handle,reg.h));
            if(v.kind==K::Static){
                U row=999;T::ReadRow copy{};
                CHECK(v.row==called&&v.specialSerial==0);
                CHECK(table.resolveForRead(a,v.handle,o,row)&&row==v.row);
                CHECK(table.readRows(a,row,1,&copy)&&copy.owner==o);
                CHECK(copy.data.bounds.centerX==o->d.bounds.centerX&&copy.data.layer==o->d.layer&&
                      copy.data.visFlags==o->d.visFlags&&copy.data.state==(o->d.state|T::Initialized));
            }else CHECK(v.row==UINT32_MAX&&eq(v.handle,{})&&v.specialSerial!=0);
            if(called++==at){
                switch(fault){
                case Fault::Interrupt:group.interrupt();break;
                case Fault::Early:CHECK(table.endRead(a));break;
                case Fault::Replace:CHECK(table.endRead(a));replacement=publish(table);break;
                case Fault::Reject:return false;
                case Fault::Nested:CHECK(!sample(true,0));break;
                case Fault::CorruptNext:++keys[3].generation;break;
                default:break;
                }
            }
            return true;
        };
        const bool ok=prep.sampleForRead(table,id,requested?requested:life,owners,keys,kinds,field,consume,stats);
        if(fault==Fault::ChangeLast)--keys.back().generation;
        if(fault==Fault::CorruptNext)--keys[3].generation;
        if(expectedCalls!=UINT32_MAX)CHECK(called==expectedCalls);
        if(replacement.tableId){
            CHECK(!ok&&table.hasReadRows(replacement,4));CHECK(table.endRead(replacement));
        }
        if(ok){
            CHECK(!table.isBusy()&&stats.batches==done+1&&I::batch(table)==before+1);
            CHECK(seq==dense&&called==n&&stage==order&&fields==std::count(kinds.begin(),kinds.end(),K::Static));
            first=compareAndCommit(expected,captures,visible,commits);
        }else CHECK(visible==prior&&stats.batches==done);
        std::cout<<"VISIT expectedOrder="<<order<<" dense="<<seq<<" ok="<<ok<<" fields="<<fields
                 <<" at="<<at<<" calls="<<called<<" publications="<<I::batch(table)-before
                 <<" commit="<<(commits!=startCommits)<<"\n";
        return ok;
    }
};

void exercise(){
    P::Group group;
    Scene a(group,11),b(group,12);
    start("AXBCD minus B plus E, old AXCDE dense ADCE, positions 0 3 2 4");
    a.mixed();
    CHECK(a.visit("AXCDE","ADCEX"));
    CHECK(a.stats.inspected==4&&a.stats.changed==4&&a.stats.bytes==132);
    CHECK(a.owners.reads==19); // 5 registration + 4 field + 5 published coverage + 5 consumption
    CHECK(a.sample(true,0));CHECK(a.stats.requests==2&&a.stats.batches==1);
    CHECK(a.visit("AXCDE","ADCEX"));CHECK(a.stats.bytes==132&&a.stats.batches==2);
    CHECK(a.sample(false,1));CHECK(a.sample(true,0));
    start("last row field, non-target interruption and A/B/A");
    a.objects['E'].d.layer=42;group.interrupt();CHECK(a.sample(true,1));CHECK(a.stats.bytes==136);
    a.objects['E'].d.bounds.centerX=77;CHECK(a.visit("AXCDE","ADCEX"));CHECK(a.stats.bytes==160);
    CHECK(a.sample(true,0));group.interrupt();CHECK(a.sample(true,1));
    b.add('A');CHECK(b.visit("A","A"));CHECK(a.sample(true,1));
    CHECK(!a.visit("","",Fault::None,0,0,b.life));CHECK(a.sample(true,1));
    const auto id=a.id;a.id=b.id;CHECK(!a.visit("","",Fault::None,0,0));a.id=id;
    CHECK(a.visit("AXCDE","ADCEX"));
    const auto version=I::version(a.table);
    a.erase(1);CHECK(I::version(a.table)==version);
    start("ACDE after removing only X; 0 2 1 3");
    CHECK(a.visit("ACDE","ADCE"));CHECK(a.visible=="ACDE");
    a.add('X',K::EmptyZero,big+1);CHECK(a.visit("ACDEX","ADCEX"));
    a.erase(4);a.add('X',K::EmptyZero,UINT64_MAX);
    CHECK(!a.prep.revoke(4,K::EmptyZero,&a.objects['X'],&a.authority[0].serial));
    CHECK(a.visit("ACDEX","ADCEX"));CHECK(I::version(a.table)==version);
    a.erase(4);CHECK(!a.prep.added(4,K::Excluded,&a.objects['X'],1));
    const auto prev=a.authority[3].h;a.erase(3);a.add('E');
    CHECK(!a.table.contains(prev)&&a.authority[3].h.generation!=prev.generation);
    CHECK(a.sample(true,1));CHECK(a.visit("ACDE","ADCE"));
    start("empty and all-special, same-address special replacement");
    Scene s(group,big);CHECK(s.visit("",""));CHECK(s.sample(true,0));
    s.add('X',K::EmptyNull,1);s.add('Y',K::Excluded,big);s.add('Z',K::EmptyZero,big+1);
    CHECK(s.visit("XYZ","XYZ"));CHECK(s.stats.inspected==0);
    s.erase(2);s.add('Z',K::EmptyZero,UINT64_MAX);CHECK(s.visit("XYZ","XYZ"));CHECK(s.stats.bytes==0);
    CHECK(!s.visit("","XYZ",Fault::Early,2,3));CHECK(s.visit("XYZ","XYZ"));
    s.prep.close();CHECK(!s.visit("","",Fault::None,0,0));
    start("duplicate, missing, wrong owner, wrong key and simultaneous swap");
    Scene w(group,42);w.add('A');w.add('C');
    auto bad=[&](){const auto old=I::batch(w.table);CHECK(!w.visit("","",Fault::None,0,0));CHECK(I::batch(w.table)==old&&!w.table.isBusy());};
    const auto frozen=snapshot(w.life,w.authority);auto k=w.keys;auto os=w.owners.members;
    w.owners.members.pop_back();bad();w.owners.members=os;
    w.keys[1]=w.keys[0];w.owners.members[1]=os[0];bad();w.keys=k;w.owners.members=os;
    std::swap(w.keys[0],w.keys[1]);bad();w.keys=k;
    std::swap(w.owners.members[0],w.owners.members[1]);bad();
    std::swap(w.keys[0],w.keys[1]);CHECK(w.visit("CA","AC",Fault::None,0,2,0,&frozen));CHECK(w.commits==0);CHECK(w.first==0&&w.visible.empty());
    w.keys=k;w.owners.members=os;group.interrupt();CHECK(w.visit("AC","AC"));
    w.erase(0);w.add('A');CHECK(w.visit("CA","CA"));
    w.erase(1);w.add('D');CHECK(w.visit("CD","CD"));
}
void failureMatrix(){
    P::Group g;
    Scene a(g,900);a.mixed();
    start("outer preparation, outer borrow, retry");
    T::Preparation outer;CHECK(a.table.beginPrepare(outer));
    CHECK(!a.visit("","",Fault::None,0,0));CHECK(a.table.nextOwner(outer)==&a.objects['A']);
    CHECK(a.table.abortPrepare(outer));auto borrow=publish(a.table);
    CHECK(!a.visit("","",Fault::None,0,0));CHECK(a.table.hasReadRows(borrow,4));CHECK(a.table.endRead(borrow));
    CHECK(a.visit("AXCDE","ADCEX"));
    const std::array<std::pair<Fault,const char*>,5> faults{{
        {Fault::Interrupt,"interrupt"},{Fault::Early,"early-end"},{Fault::Replace,"replacement-borrow"},
        {Fault::Reject,"consumer-refusal"},{Fault::Nested,"nested-sample"}}};
    for(auto f:faults)for(U at:{0U,1U,2U,3U,4U}){
        start(std::string(f.second)+" ordinal="+std::to_string(at));
        const auto c=a.commits;const auto old=I::batch(a.table);
        CHECK(!a.visit("","ADCEX",f.first,at,at+1));CHECK(!a.table.isBusy());
        CHECK(a.commits==c&&I::batch(a.table)==old+(f.first==Fault::Replace?2:1));
        CHECK(a.sample(true,1));CHECK(a.visit("AXCDE","ADCEX"));CHECK(a.commits==c+1);
    }
    for(auto f:{Fault::FieldBreak,Fault::FieldReject,Fault::BadBox})for(U at:{0U,2U,3U}){
        start("prepare failure kind="+std::to_string(int(f))+" at="+std::to_string(at));
        const auto old=I::batch(a.table);CHECK(!a.visit("","",f,at,0));
        CHECK(!a.table.isBusy()&&I::batch(a.table)==old);
        CHECK(a.sample(true,1));CHECK(a.visit("AXCDE","ADCEX"));
    }
    start("deliberate illegal key changes after last field and between rows");
    CHECK(!a.visit("","ADCEX",Fault::ChangeLast,3,0));
    CHECK(a.visit("AXCDE","ADCEX"));
    CHECK(!a.visit("","ADCEX",Fault::CorruptNext,0,1));
    CHECK(a.visit("AXCDE","ADCEX"));
}
void accounting(){
    start("5000 registrations, growth and reads");
    P::Group group;P p(group,78);T table;Counts stats;
    std::vector<Obj> obj(5000);View v;
    std::vector<P::Key> keys;std::vector<K> kinds;std::vector<H> hs;
    for(U i=0;i<5000;i++){
        auto &o=obj[i];o.d.layer=i+1;
        const auto h=table.insert(&o);CHECK(h.tableId);hs.push_back(h);
        CHECK(p.added(i,K::Static,&o,0));
        keys.push_back({h.slot,h.generation});kinds.push_back(K::Static);v.members.push_back(&o);
        const auto s=p.storage();CHECK(s.mapRequired==4ULL*(i+1));
        if(i==3594||i==3595||i==4999)std::cout<<"MAP rows="<<i+1<<" used="<<s.mapRequired<<" capacity="<<s.mapCapacity<<" overlap="<<s.peakCapacity<<"\n";
    }
    const auto s=p.storage();CHECK(s.mapRequired==20000&&s.mapCapacity==21572&&s.peakCapacity==35952);
    auto fields=[](const Obj *o,D &d)noexcept{d=o->d;return true;};
    U used=0;
    auto consume=[&](const Ticket &a,const P::Identity &i)noexcept{
        CHECK(i.position==used&&i.row==used&&eq(i.handle,hs[used])&&table.hasReadRows(a,5000));++used;return true;
    };
    CHECK(p.sampleForRead(table,hs[0].tableId,78,v,keys,kinds,fields,consume,stats));
    CHECK(used==5000&&v.reads==20000&&stats.bytes==165000);
    auto ack=[](const Ticket &,U)noexcept{return true;};
    v.reads=0;CHECK(p.sample(table,hs[0].tableId,v,keys,kinds,true,fields,ack,stats));
    CHECK(v.reads==0&&stats.batches==1);
    CHECK(p.sample(table,hs[0].tableId,v,keys,kinds,false,fields,ack,stats));CHECK(v.reads==10000);
    v.reads=0;used=0;
    CHECK(p.sampleForRead(table,hs[0].tableId,78,v,keys,kinds,fields,consume,stats));
    CHECK(used==5000&&v.reads==20000&&stats.bytes==165000);
    CHECK(stats.requests==4&&stats.batches==3&&stats.inspected==15000);
    CHECK(sizeof(P::Group)==24&&sizeof(P::Identity)==48);
    std::cout<<"LAYOUT group="<<sizeof(P::Group)<<" identity="<<sizeof(P::Identity)<<" preparation="<<sizeof(P)
             <<" offsets="<<offsetof(P::Identity,lifetime)<<","<<offsetof(P::Identity,specialSerial)<<","
             <<offsetof(P::Identity,handle)<<","<<offsetof(P::Identity,position)<<","<<offsetof(P::Identity,row)<<","<<offsetof(P::Identity,kind)
             <<" ownerReads="<<v.reads<<" visited="<<used<<" tableCapacity="<<table.capacityBytes()<<"\n";
}
void oracleCases(){
    P::Group group;
    auto probe=[](Scene &x,const Ledger &original,const std::string &order,const std::string &dense,U where){
        const auto was=x.visible;const auto count=x.commits;
        CHECK(x.visit(order,dense,Fault::None,0,UINT32_MAX,0,&original));
        CHECK(x.first==where&&x.commits==count&&x.visible==was);
    };
    start("swap away from first, both models hidden");
    Scene a(group,70);
    for(char id:std::string("ABCD"))a.add(id);
    CHECK(a.visit("ABCD","ABCD"));
    const auto old=snapshot(a.life,a.authority);
    for(int hidden=0;hidden<2;++hidden){
        if(hidden){
            a.objects['B'].d.state&=~T::Enabled;a.objects['D'].d.state&=~T::Enabled;
        }
        std::swap(a.keys[1],a.keys[3]);std::swap(a.owners.members[1],a.owners.members[3]);
        probe(a,old,"ADCB","ABCD",1);
        std::swap(a.keys[1],a.keys[3]);std::swap(a.owners.members[1],a.owners.members[3]);
        CHECK(a.visit("ABCD","ABCD")&&a.first==UINT32_MAX);
    }
    start("same length edited history and same-slot generation");
    a.erase(3);a.add('E');probe(a,old,"ABCE","ABCE",3);
    CHECK(a.visit("ABCE","ABCE")&&a.visible=="ABCE");
    const auto prior=snapshot(a.life,a.authority);
    a.erase(3);a.add('E');CHECK(a.authority[3].h.slot==prior[3].handle.slot);
    probe(a,prior,"ABCE","ABCE",3);CHECK(a.visit("ABCE","ABCE")&&a.first==UINT32_MAX);
    start("serial only on same special owner");
    a.add('X',K::EmptyNull,big);
    const auto before=snapshot(a.life,a.authority);
    a.erase(4);a.add('X',K::EmptyNull,UINT64_MAX);
    probe(a,before,"ABCEX","ABCEX",4);
    CHECK(a.visit("ABCEX","ABCEX")&&a.first==UINT32_MAX);
    start("wrong table only; different lifetime only");
    Scene o(group,71),other(group,71);o.add('A');other.add('A');
    const auto origin=snapshot(o.life,o.authority);
    CHECK(origin[0].handle.tableId!=other.id);probe(other,origin,"A","A",0);
    CHECK(other.visit("A","A")&&other.commits==1);
    Scene x(group,72),y(group,73);x.add('Z',K::Excluded,big);y.add('Z',K::Excluded,big);
    probe(y,snapshot(x.life,x.authority),"Z","Z",0);
    CHECK(y.visit("Z","Z")&&y.commits==1);
    start("mutate stable capture after borrow; position, kind, owner, length, and missing record");
    const auto keys=snapshot(a.life,a.authority);
    for(int test=0;test<6;++test){
        Ledger projection=keys;unsigned at=2;
        if(test==0)projection[at].position=1;
        if(test==1)projection[at].kind=K::Excluded;
        if(test==2)projection[at].owner='M';
        if(test==3){projection.pop_back();at=4;}
        if(test==4){projection.push_back(keys.back());at=5;}
        if(test==5){projection[at].handle.generation+=1;}
        std::string visible="previous";unsigned commits=0;
        CHECK(compareAndCommit(keys,projection,visible,commits)==at);
        CHECK(visible=="previous"&&commits==0);
        CHECK(compareAndCommit(keys,keys,visible,commits)==UINT32_MAX&&visible=="ABCEX"&&commits==1);
    }
}
int main(){tickets();exercise();failureMatrix();accounting();
    std::cout<<"ORIGINAL cases="<<cases<<" checks="<<checks<<"\n";
    const auto checkpoint=checks;CHECK(cases==44&&checkpoint==28471);oracleCases();
    std::cout<<"PASS cases="<<cases<<" checks="<<checks<<"\n";}
