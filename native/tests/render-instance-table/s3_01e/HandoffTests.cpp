#include "scene/instance-table/CameraHandoff.h"
#include <cstdlib>
#include <iostream>
#include <vector>
#include <string>
using namespace cc::scene;
using T=InstanceTable;
using P=ScenePreparation;
using K=P::Kind;
using H=CameraHandoff;
using U=uint32_t;
using L=uint64_t;
static int checks;
#define TEST(x) do{++checks;if(!(x)){std::cerr<<"FIRST line "<<__LINE__<<" expected "<<#x<<"\n";std::exit(1);}}while(0)
struct Metrics { L requests{},batches{},inspected{},changed{},bytes{}; };
struct Obj{char label;};
struct View{
    std::vector<Obj*> members;
    size_t size()const noexcept{return members.size();}
    Obj*operator[](size_t i)const noexcept{return members[i];}
};
constexpr L serial=(L(1)<<53)+1;
struct TestScene{
    P::Group group;
    T table;
    P prep{group,91};
    L id{};
    Metrics stats;
    View v;
    std::vector<P::Key> keys;
    std::vector<K> kinds;
    std::vector<L> serials;
    Obj a{'A'},x{'X'},b{'B'},c{'C'},d{'D'},e{'E'},sky{'S'},other{'U'};
    T::Handle add(Obj* obj,K kind=K::Static,L ticket=0){
        T::Handle h{};
        if(kind==K::Static){h=table.insert(obj);TEST(h.tableId);id=h.tableId;}
        TEST(prep.added(v.size(),kind,obj,ticket));
        v.members.push_back(obj);keys.push_back({h.slot,h.generation});kinds.push_back(kind);serials.push_back(ticket);return h;
    }
    void erase(U pos){
        auto k=keys.at(pos);
        if(kinds[pos]==K::Static)TEST(table.eraseIfOwner({id,k.slot,k.generation},v[pos]));
        TEST(prep.revoke(pos,kinds[pos],v[pos],&serials[pos]));
        v.members.erase(v.members.begin()+pos);keys.erase(keys.begin()+pos);
        kinds.erase(kinds.begin()+pos);serials.erase(serials.begin()+pos);
    }
    void mixed(){
        add(&a);add(&x,K::EmptyNull,serial);auto stale=add(&b);add(&c);add(&d);
        erase(2);auto repl=add(&e);TEST(stale.slot==1&&repl.slot==1&&stale.generation==1&&repl.generation==2&&!table.contains(stale));
    }
    bool sample(H& h,const std::string& order,U cap=UINT32_MAX,U cut=UINT32_MAX){
        TEST(h.allocate(cap==UINT32_MAX?v.size():cap));
        std::string seq;T::ReadTicket expired{};U visits=0;
        auto ok=prep.sampleForRead(table,id,91,v,keys,kinds,
            [](const Obj*o,T::Data& row)noexcept{row.layer=static_cast<U>(o->label);return true;},
            [&](const T::ReadTicket& ticket,const P::Identity& i)noexcept{
                expired=ticket;
                if(i.kind==K::Static){U row=UINT32_MAX;TEST(table.resolveForRead(ticket,i.handle,v[i.position],row)&&row==i.row);seq+=char('0'+i.position);}
                else TEST(i.specialSerial==serials[i.position]&&i.row==UINT32_MAX);
                if(visits++==cut)group.interrupt();
                return h.stage(i);
            },stats);
        TEST(!table.isBusy());
        if(visits)TEST(!table.endRead(expired));
        if(ok){TEST(seq==order);h.publish(91,group.revision());}
        return ok;
    }
    bool cmp(H& h,const std::vector<Obj*>& legacy,L tid=0){
        return h.compare(prep,table,tid?tid:id,v,keys,kinds,legacy,&sky);
    }
};
// The fixture keeps these owners alive. No handle is derived from the candidate's output.
struct Evidence {
    bool matched;
    U first;
    U count;
};
static Evidence observe(const char* name, const H& capture, bool matched) {
    std::string trace;
    U count=0;
    capture.ordered([&](L life,U pos,K kind,L tableId,L token) {
        if(count++) trace+=";";
        trace+=std::to_string(life)+"/"+std::to_string(pos)+"/"+std::to_string(U(kind))+
            "/"+std::to_string(tableId)+"/"+std::to_string(token);
    });
    const auto first=capture.firstMismatch();
    std::cout<<name<<" match="<<matched<<" first="<<first<<" ordered="<<count<<" ids="<<trace<<"\n";
    return {matched,first,count};
}
// Only p3 exports matchesOwner. Both versions exercise the same two strict repros.
#ifndef QA_COMPARE_P2
static void expect(Evidence result,bool match,U first,U count) {
    TEST(result.matched==match&&result.first==first&&result.count==count);
}

namespace cc::scene {
struct InstanceTableTest {
    static void damage(TestScene& s,H& h) {
        auto& t=s.table;
        const auto* e=t._owners.back();
        TEST(e==&s.e);
        t._owners.pop_back();
        expect(observe("short-owner-column",h,s.cmp(h,{&s.c})),false,4,0);
        t._owners.push_back(e);
        U reverse=t._rowToSlot.at(1);
        TEST(reverse==3);
        t._rowToSlot[1]=2;
        expect(observe("bad-reverse",h,s.cmp(h,{&s.c})),false,3,0);
        t._rowToSlot[1]=reverse;
        t._slots[3].row=UINT32_MAX;
        expect(observe("bad-forward",h,s.cmp(h,{&s.c})),false,3,0);
        t._slots[3].row=1;
        t._owners[1]=nullptr;
        expect(observe("null-registered",h,s.cmp(h,{&s.c})),false,3,0);
        t._owners[1]=&s.d;
    }
};
}
static void ownerEdges() {
    TestScene s;s.mixed();
    H cap;TEST(s.sample(cap,"0324"));cap.accept(2);
    auto check=[&](const char* label,U first){
        expect(observe(label,cap,s.cmp(cap,{&s.c})),false,first,0);
    };
    s.v.members[0]=&s.other;check("sequence-zero",0);s.v.members[0]=&s.a;
    s.v.members[3]=&s.other;check("sequence-three",3);s.v.members[3]=&s.d;
    expect(observe("global-wrong-table",cap,s.cmp(cap,{&s.c},s.id+1)),false,UINT32_MAX,0);
    s.v.members[3]=nullptr;check("null-input",3);s.v.members[3]=&s.d;
    expect(observe("same-capture-success",cap,s.cmp(cap,{&s.c})),true,UINT32_MAX,1);
    InstanceTableTest::damage(s,cap);
    auto keys=s.keys;
    s.keys.pop_back();check("short-keys",UINT32_MAX);s.keys=keys;
    auto handle=T::Handle{s.id,0,1};
    TEST(s.table.matchesOwner(handle,&s.a)&&!s.table.matchesOwner(handle,nullptr));
    T::Preparation work;
    TEST(s.table.beginPrepare(work)&&!s.table.matchesOwner(handle,&s.a));
    check("outer-prepare",UINT32_MAX);
    Obj* dense[]={&s.a,&s.d,&s.c,&s.e};
    for(U i=0;i<4;++i)TEST(s.table.prepareRow(work,i,dense[i],{}));
    auto ticket=s.table.publishAndRead(work);
    TEST(ticket.tableId==s.id&&!s.table.matchesOwner(handle,&s.a));
    check("outer-read",UINT32_MAX);
    TEST(s.table.hasReadRows(ticket,4)&&s.table.endRead(ticket));
    P another(s.group,92);
    expect(observe("wrong-lifetime",cap,cap.compare(another,s.table,s.id,s.v,s.keys,s.kinds,
        std::vector<Obj*>{&s.c},&s.sky)),false,UINT32_MAX,0);
    TestScene foreign;foreign.mixed();
    TEST(foreign.id!=s.id&&!foreign.table.matchesOwner(handle,&s.a));
    expect(observe("other-table",cap,foreign.cmp(cap,{&foreign.c})),false,UINT32_MAX,0);
    s.group.interrupt();check("interrupted",UINT32_MAX);
    H fresh;TEST(s.sample(fresh,"0324"));fresh.accept(2);
    expect(observe("fresh-retry",fresh,s.cmp(fresh,{&s.c})),true,UINT32_MAX,1);
}
#endif
int main(int argc,char** argv){
    const bool inject=argc==2&&std::string(argv[1])=="--owner-after-read";
    TEST(argc==1||inject);
    TEST(sizeof(H::Entry)==16);
    H bad;TEST(!bad.allocate(L(UINT32_MAX)+1));TEST(bad.allocate(0));TEST(!bad.allocate(1));
    TestScene s;s.mixed();
    H normal;TEST(s.sample(normal,"0324"));normal.sky();for(U a:{0,1,2,3,4})normal.accept(a);
    std::vector<Obj*> list{&s.sky,&s.a,&s.x,&s.c,&s.d,&s.e};
    TEST(s.cmp(normal,list));std::string out;
    const U slots[]={0,UINT32_MAX,2,3,1};
    normal.ordered([&](L life,U i,K kind,L table,L token){
        TEST(life==91);
        if(i==UINT32_MAX){TEST(kind==K::Unknown&&!table&&!token);out+='S';return;}
        if(i==1)TEST(kind==K::EmptyNull&&token==serial&&!table);
        else TEST(kind==K::Static&&table==s.id&&token==((L(i==4?2:1)<<32)|slots[i]));
        out+=s.v[i]->label;
    });
    TEST(out=="SAXCDE");std::cout<<out<<" dense=ADCE 0324 bytes="<<normal.bytes()<<"\n";
    TEST(!s.cmp(normal,list,s.id+1));auto orig=s.keys[4];s.keys[4].generation=1;
    TEST(!s.cmp(normal,list)&&normal.firstMismatch()==4);s.keys[4]=orig;
    auto changed=list;changed[1]=&s.other;
    TEST(!s.cmp(normal,changed));U emitted=0;normal.ordered([&](auto...){++emitted;});TEST(emitted==0);
    for(U i:{0,1,2,4}){
        H cut;TEST(!s.sample(cut,"",UINT32_MAX,i));TEST(!s.cmp(cut,{}));
    }
    H shortbuf;TEST(!s.sample(shortbuf,"",4));TEST(!s.cmp(shortbuf,{}));
    H repeat;TEST(s.sample(repeat,"0324"));repeat.accept(1);repeat.accept(1);TEST(!s.cmp(repeat,{&s.x}));
    H behind;TEST(s.sample(behind,"0324"));behind.accept(3);behind.accept(1);TEST(!s.cmp(behind,{&s.d}));
    H hidden;TEST(s.sample(hidden,"0324"));hidden.accept(2);TEST(s.cmp(hidden,{&s.c}));
    bool failed=false;
    H vis;
    if(inject){
        // Faults are injected after endRead, outside normal RenderScene mutation APIs.
        // Use a clean capture per case and print *both* results even on a defective build.
        s.v.members[0]=&s.other;
        auto invisible=observe("hidden-replaced",hidden,s.cmp(hidden,{&s.c}));
        H invalid;TEST(!s.sample(invalid,""));s.v.members[0]=&s.a;
        TEST(s.sample(vis,"0324"));vis.accept(0);
        s.v.members[0]=&s.other;
        auto visible=observe("visible-legacy-replaced",vis,s.cmp(vis,{&s.other}));
        TEST(!s.cmp(vis,{&s.a}));
        s.v.members[0]=&s.a;s.v.members[1]=&s.other;TEST(!s.cmp(vis,{&s.a}));s.v.members[1]=&s.x;
        for(auto result:{invisible,visible})
            if(result.matched||result.first!=0||result.count!=0)failed=true;
    }else{
        TEST(s.sample(vis,"0324"));vis.accept(0);TEST(s.cmp(vis,{&s.a}));
        auto origA=s.v.members[0];
        s.group.interrupt();
        s.v.members[0]=&s.other;
        TEST(!s.cmp(vis,{&s.other})&&!s.cmp(hidden,{&s.c}));
        s.v.members[0]=origA;
    }
    s.group.interrupt();TEST(!s.cmp(vis,{&s.a}));
    // Freeze the complete independent enrollment projection before mutating either input.
    const auto expectedOwners=s.v.members;
    const auto expectedKeys=s.keys;
    const auto expectedKinds=s.kinds;
    const auto expectedSerials=s.serials;
    const auto expectedTable=s.id;
    auto firstOldDifference=[&]()->U{
        for(U i=0;i<expectedOwners.size();++i){
            if(i>=s.v.size()||i>=s.keys.size()||i>=s.kinds.size()||i>=s.serials.size()||
               expectedOwners[i]!=s.v[i]||expectedKinds[i]!=s.kinds[i]||expectedTable!=s.id||
               expectedKeys[i].slot!=s.keys[i].slot||expectedKeys[i].generation!=s.keys[i].generation||
               expectedSerials[i]!=s.serials[i])return i;
        }
        return s.v.size()==expectedOwners.size()?UINT32_MAX:U(expectedOwners.size());
    };
    TEST(firstOldDifference()==UINT32_MAX);
    std::swap(s.keys[0],s.keys[2]);std::swap(s.v.members[0],s.v.members[2]);
    H common;TEST(s.sample(common,"2304"));common.accept(0);
    const bool local=s.cmp(common,{&s.c});
    auto first=firstOldDifference();
    const bool commit=local&&first==UINT32_MAX;
    TEST(local&&!commit&&first==0);
    std::cout<<"joint static swap local="<<local<<" first="<<first<<" expected="<<expectedOwners[first]->label
             <<" actual="<<s.v[first]->label<<" independent commit="<<commit<<"\n";
    std::swap(s.keys[0],s.keys[2]);std::swap(s.v.members[0],s.v.members[2]);TEST(!s.cmp(common,{&s.a}));
    H before;TEST(s.sample(before,"0324"));s.erase(1);TEST(!s.cmp(before,{}));H after;TEST(s.sample(after,"0213"));
    TEST(s.cmp(after,{}));s.erase(3);auto again=s.add(&s.e);TEST(again.slot==1&&again.generation==3&&!s.cmp(after,{}));
    H re;TEST(s.sample(re,"0213"));TEST(s.cmp(re,{}));
    s.add(&s.x,K::Excluded,UINT64_MAX);H end;TEST(s.sample(end,"0213"));end.accept(4);TEST(s.cmp(end,{&s.x}));
    end.ordered([](L,U i,K k,L t,L x){TEST(i==4&&k==K::Excluded&&!t&&x==UINT64_MAX);});
    TEST(firstOldDifference()!=UINT32_MAX);
#ifndef QA_COMPARE_P2
    ownerEdges();
#endif
    TestScene empty;H zero;TEST(empty.sample(zero,""));TEST(empty.cmp(zero,{}));
    TestScene bulk;std::vector<Obj> rows(5000);
    for(auto& row:rows)bulk.add(&row);
    H big;TEST(big.allocate(5000));const auto st=bulk.prep.storage();
    std::cout<<"rows=5000 used="<<big.bytes()<<" map="<<st.mapRequired<<" capacity="<<st.mapCapacity<<" overlap="<<st.peakCapacity<<" entry="<<sizeof(H::Entry)<<" capture="<<sizeof(H)<<" group="<<sizeof(P::Group)<<" identity="<<sizeof(P::Identity)<<"\n";
    TEST(big.bytes()==80000&&st.mapRequired==20000);
    std::cout<<"checks="<<checks<<" controlled probes complete\n";
    return failed?2:0;
}
