// Geometry and published identity test, without an engine frame or scene.
#include "scene/instance-table/ScenePreparation.h"
#include "core/geometry/AABB.h"
#include "core/geometry/Frustum.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
using namespace cc::geometry;
using P=cc::scene::ScenePreparation;
using T=cc::scene::InstanceTable;
using K=P::Kind;
#define QA(test) do{if(!(test)){std::cerr<<"FIRST line="<<__LINE__<<" expected="<<#test<<"\n";std::exit(1);}}while(false)
void cube(Frustum &f,float x){
    const float n[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for(unsigned i=0;i<6;i++){
        auto &p=*f.planes[i];p.n.set(n[i][0],n[i][1],n[i][2]);p.d=x*n[i][0]-1;
    }
}
struct Item{char id;T::Data data;bool blocked{};};
struct Metrics{uint64_t requests{},batches{},inspected{},changed{},bytes{};};
bool inside(const T::Data &d,const Frustum &f){
    const auto &v=d.bounds;AABB box;
    box.center.set(v.centerX,v.centerY,v.centerZ);box.halfExtents.set(v.halfX,v.halfY,v.halfZ);
    return box.aabbFrustum(f);
}
int main(){
    Frustum f;cube(f,0);
    T::Data test{};unsigned samples=0;
    for(int a=-8;a<=8;a++)for(int b=-8;b<=8;b++)for(int c=-8;c<=8;c++)for(int s=0;s<=2;s++){
        const float r=.25F*s;
        test.bounds={.25F*a,.25F*b,.25F*c,r,r,r};
        const bool expected=std::abs(a)<=4+s&&std::abs(b)<=4+s&&std::abs(c)<=4+s;
        QA(inside(test,f)==expected);++samples;
    }
    std::cout<<"geometry six inward planes including equality "<<samples<<"\n";
    Item objs[5]{};
    for(int i=0;i<5;++i){
        objs[i].id="AXCDE"[i];
        objs[i].data={{0,0,0,.5F,.5F,.5F},1,0,T::Enabled|T::HasNode|T::HasBounds};
    }
    P::Group group;P prep(group,91);T table;Metrics stats;
    std::vector<Item*> view;
    std::vector<P::Key> keys;
    std::vector<K> kinds;
    uint64_t tableId=0;
    Item B{'B',objs[0].data};
    auto add=[&](Item &item){
        const bool special=item.id=='X';T::Handle h{};
        if(!special){h=table.insert(&item);QA(h.tableId);tableId=h.tableId;}
        auto k=special?K::Excluded:K::Static;
        QA(prep.added(view.size(),k,&item,special?UINT64_MAX:0));view.push_back(&item);
        keys.push_back({h.slot,h.generation});kinds.push_back(k);return h;
    };
    add(objs[0]);add(objs[1]);const auto old=add(B);add(objs[2]);add(objs[3]);
    QA(prep.revoke(2,K::Static,&B,nullptr));QA(table.eraseIfOwner(old,&B));
    view.erase(view.begin()+2);keys.erase(keys.begin()+2);kinds.erase(kinds.begin()+2);
    const auto E=add(objs[4]);QA(E.slot==old.slot&&E.generation!=old.generation);
    auto check=[&](const std::string &label,uint32_t mask,const std::string &want,bool sky=false){
        std::string original=sky?"S":"";
        for(const auto *m:view){
            const auto &d=m->data;
            if(!(d.state&T::Enabled)||!(d.state&T::HasNode)||m->blocked)continue;
            if(((mask&d.layer)==d.layer)||(mask&d.visFlags)){
                if(!(d.state&T::HasBounds)||inside(d,f))original+=m->id;
            }
        }
        QA(original==want);
        std::vector<std::string> ids(5);std::string stage(5,'.'),seq;
        const auto fields=[](const Item *m,T::Data &d)noexcept{d=m->data;return true;};
        const auto read=[&](const T::ReadTicket &w,const P::Identity &i)noexcept{
            QA(i.position<5&&i.lifetime==91);
            auto *m=view[i.position];seq+=m->id;
            ids[i.position]=std::string(1,m->id)+" "+std::to_string(i.lifetime)+" "+std::to_string(i.handle.tableId)+" "+
              std::to_string(i.handle.slot)+" "+std::to_string(i.handle.generation)+" "+std::to_string(i.specialSerial)+" "+std::to_string(int(i.kind));T::Data d{};
            if(i.kind==K::Static){
                T::ReadRow rr;
                QA(table.readHandle(w,i.handle,rr)&&rr.owner==m);d=rr.data;
                QA(!table.readHandle(w,old,rr));
            }else{
                QA(i.specialSerial==UINT64_MAX&&i.row==UINT32_MAX&&i.handle.tableId==0);
                d=m->data;
            }
            if((d.state&3)==3&&!m->blocked&&((d.layer&~mask)==0||(d.visFlags&mask)!=0)
                &&(!(d.state&T::HasBounds)||inside(d,f)))stage[i.position]=m->id;
            return true;
        };
        QA(prep.sampleForRead(table,tableId,91,view,keys,kinds,fields,read,stats));QA(!table.isBusy());
        if(label=="C03-C05")for(const auto &id:ids)std::cout<<"ID "<<id<<"\n";
        std::string candidate=sky?"S":"";
        for(char v:stage)if(v!='.')candidate+=v;
        QA(seq=="ADCEX"&&candidate==original);
        std::cout<<label<<" old="<<original<<" dense="<<seq<<" restored="<<candidate<<" submit=old-only\n";
    };
    check("C03-C05",1,"SAXCDE",true);
    objs[1].blocked=true;objs[2].data.layer=3;objs[3].data.state&=~T::HasNode;objs[4].data.state&=~T::Enabled;
    check("LOD-partial-mask-no-node-disabled",1,"A");
    objs[2].data.visFlags=1;objs[3].data.visFlags=1;objs[4].data.state|=T::Enabled;objs[4].data.layer=0;
    check("visFlags-and-zero-layer",1,"ACE");
    objs[1].blocked=false;objs[1].data.bounds.centerX=8;objs[2].data.bounds.centerX=8;
    objs[2].data.state&=~T::HasBounds;objs[4].data.bounds.centerX=1.5F;
    check("outside-special-unbounded-and-tangent",1,"ACE");
    objs[0].data.bounds.centerX=8;check("late-parent-move",1,"CE");
    cube(f,8);check("camera-two",1,"AXC");
    cube(f,0);check("camera-one-again",1,"CE");
    std::cout<<"PASS published geometry, no graph dispatch\n";
}
