// Independent CPU query caller. No RenderScene, pipeline, real dispatch or timers.
#include "scene/instance-table/ScenePreparation.h"
#include "core/geometry/AABB.h"
#include "core/geometry/Frustum.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>
using P=cc::scene::ScenePreparation;
using T=cc::scene::InstanceTable;
using K=P::Kind;
using U=uint32_t;
using L=uint64_t;
using Names=std::vector<U>;
using namespace cc::geometry;
#define CHECK(t) do{if(!(t)){std::cerr<<"FIRST line="<<__LINE__<<" "<<#t<<"\n";std::exit(1);}}while(false)
struct Metrics{L requests{},batches{},inspected{},changed{},bytes{};};
struct Obj{U name;T::Data data;bool lod;};
struct Expected{L lifetime;T::Handle h;L serial;U old,name;K kind;};
enum class Cut{None,BeforeCopy,AfterCopy,Special};
enum class Route{Ordinary,Octree,Light,Shadow,Probe};
constexpr U sky=UINT32_MAX;
static bool original(const Obj& x,U mask){
    const auto& a=x.data;
    if(!(a.state&T::Enabled)||!(a.state&T::HasNode)||x.lod)return false;
    if((a.layer&mask)!=a.layer && !(a.visFlags&mask))return false;
    if(!(a.state&T::HasBounds))return true;
    // Independent interval oracle for the axis-aligned cube, tangent is visible.
    const auto &v=a.bounds;
    return v.centerX-v.halfX<=1 && v.centerX+v.halfX>=-1 &&
           v.centerY-v.halfY<=1 && v.centerY+v.halfY>=-1 &&
           v.centerZ-v.halfZ<=1 && v.centerZ+v.halfZ>=-1;
}
struct Input {
    P::Group group;P prep{group,39};T table;Metrics stats;L tableId{};
    std::vector<Obj> list;std::vector<Obj*> owners;
    std::vector<K> kinds;std::vector<P::Key> keys;
    std::vector<Expected> expected;U n;bool relocated{};Frustum frustum;
    Input(U rows,bool mixed):n(rows){
        for(U i=0;i<6;++i){
            const auto sign=i%2?-1.F:1.F;
            auto &plane=frustum.planes[i];
            plane->n.set(i/2==0?sign:0,i/2==1?sign:0,i/2==2?sign:0);plane->d=-1;
        }
        L serial=9007199254740992ULL;
        list.reserve(n+5);
        auto push=[&](bool special){
            const U j=static_cast<U>(list.size());
            T::Data data{{0,0,0,.5F,.5F,.5F},1,0,T::Enabled|T::HasNode|T::HasBounds};
            switch(j%11){
            case 1:data.state&=~T::HasNode;data.visFlags=3;break;
            case 2:data.state&=~T::Enabled;break;
            case 3:data.layer=3;break;
            case 4:data.layer=3;data.visFlags=1;break;
            case 5:data.layer=0;break;
            case 6:data.bounds.centerX=7;break;
            case 7:data.bounds.centerX=1.5F;break;
            case 8:data.bounds.centerX=9;data.state&=~T::HasBounds;break;
            case 9:data.layer=2;break;
            }
            list.push_back({j+100,data,j%11==10});
            auto *owner=&list.back();T::Handle h{};
            if(!special){h=table.insert(owner);CHECK(h.tableId);tableId=h.tableId;}
            const K kind=special?K::Excluded:K::Static;
            const L no=special?++serial:0;
            CHECK(prep.added(j,kind,owner,no));
            expected.push_back({39,h,no,j,owner->name,kind});
            owners.push_back(owner);keys.push_back({h.slot,h.generation});kinds.push_back(kind);
        };
        if(mixed)push(true);
        for(U i=0;i<n;i++){
            if(mixed&&(i==31||i==32||i==64))push(true);
            push(false);
        }
        if(mixed)push(true);
    }
    void rehangAtBoundary(){
        // Keep object addresses stable and perform a real removal. The final
        // static row fills row 31. Reattach at the old list tail with a new key.
        U position=0,count=0;
        for(;position<kinds.size();++position){
            if(kinds[position]==K::Static&&count++==31)break;
        }
        CHECK(n>32 && position<kinds.size());
        const auto gone=expected[position].h;const L serial=0;
        auto *reused=owners[position];
        CHECK(prep.revoke(position,K::Static,reused,&serial));
        CHECK(table.eraseIfOwner(gone,reused));
        owners.erase(owners.begin()+position);keys.erase(keys.begin()+position);
        kinds.erase(kinds.begin()+position);expected.erase(expected.begin()+position);
        for(U j=position;j<expected.size();++j)expected[j].old=j;
        reused->name+=10000;reused->lod=false;
        reused->data={{0,0,0,1,1,1},0,0,T::Enabled|T::HasNode|T::HasBounds};
        const auto h=table.insert(reused);
        CHECK(h.slot==gone.slot&&h.generation!=gone.generation&&!table.contains(gone));
        const auto last=static_cast<U>(owners.size());
        CHECK(prep.added(last,K::Static,reused,0));
        expected.push_back({39,h,0,last,reused->name,K::Static});
        owners.push_back(reused);keys.push_back({h.slot,h.generation});kinds.push_back(K::Static);
        relocated=true;std::cout<<"REHANG rows="<<n<<" oldPosition="<<position<<" newPosition="<<last<<" slot="<<h.slot
            <<" oldGeneration="<<gone.generation<<" newGeneration="<<h.generation<<"\n";
    }
    void query(Route route,U mask,Cut fault=Cut::None,U at=0){
        if(route!=Route::Ordinary){
            // Routing assertion only. The caller bypasses the trial and preserves
            // the corresponding legacy producer's opaque result unchanged.
            const L requests=stats.requests;
            const Names legacy{700+static_cast<U>(route)};
            group.interrupt();
            const auto &submitted=legacy;
            CHECK(&submitted==&legacy && stats.requests==requests);
            std::cout<<"legacy-only route="<<int(route)<<" trial=0\n";return;
        }
        const auto ledger=expected; // value snapshot, no borrowed pointer
        Names legacy{sky};
        for(auto *item:owners)if(original(*item,mask))legacy.push_back(item->name);
        // Full identity comparison includes suppressed objects. Row is never
        // carried across the ticket boundary. Staging contains scalar values only.
        std::vector<Expected> staged(list.size());
        std::vector<uint8_t> flags(list.size());
        std::array<U,32> positions{};
        std::array<T::ReadRow,32> buf{};
        U placed=0,used=0,first=0,blocks=0,seen=0,specials=0;
        auto project=[&](U index,const T::Data &a){
            if(owners[index]->lod || (a.state&3)!=3 || ((a.layer&~mask)&&!(a.visFlags&mask)))return;
            if(a.state&T::HasBounds){
                const auto &v=a.bounds;AABB box;
                box.center.set(v.centerX,v.centerY,v.centerZ);box.halfExtents.set(v.halfX,v.halfY,v.halfZ);
                if(!box.aabbFrustum(frustum))return;
            }
            flags[index]=1;
        };
        auto consume=[&](const T::ReadTicket& ticket,const P::Identity& item)noexcept{
            CHECK(item.position<list.size() && table.hasReadRows(ticket,n));++seen;
            const U j=item.position;const auto *o=owners[j];
            CHECK(staged[j].lifetime==0);
            staged[j]={item.lifetime,item.handle,item.specialSerial,j,o->name,item.kind};
            if(item.kind!=K::Static){
                CHECK(first==n&&!used&&item.row==UINT32_MAX&&item.specialSerial>9007199254740992ULL);
                project(j,o->data);
                if(fault==Cut::Special && specials==at)group.interrupt();
                ++specials;return true;
            }
            CHECK(item.row==first+used&&used<32);
            if(relocated&&item.row==31)CHECK(item.handle.slot==n-1);
            if(relocated&&item.row==n-1)CHECK(item.handle.slot==31&&item.position==owners.size()-1);
            positions[used++]=j;++placed;
            if(used==32||first+used==n){
                if(fault==Cut::BeforeCopy && blocks==at){group.interrupt();return true;}
                CHECK(table.readRows(ticket,first,used,buf.data()));
                for(U k=0;k<used;++k){
                    const U pos=positions[k];
                    CHECK(buf[k].owner==owners[pos] && (buf[k].data.state&T::Initialized));
                    project(pos,buf[k].data);
                    buf[k]={};
                }
                first+=used;used=0;
                if(fault==Cut::AfterCopy && blocks==at)group.interrupt();
                ++blocks;
            }
            return true;
        };
        const bool ok=prep.sampleForRead(table,tableId,39,owners,keys,kinds,
            [](const Obj *o,T::Data &a)noexcept{a=o->data;return true;},consume,stats);
        CHECK(!table.isBusy());
        for(const auto &v:buf)CHECK(v.owner==nullptr);
        Names shadow;
        if(ok){
            CHECK(!used&&first==n&&blocks==(n+31)/32&&seen==ledger.size());
            shadow.push_back(sky);
            for(U i=0;i<ledger.size();++i){
                const auto &a=ledger[i];const auto &z=staged[i];
                CHECK(a.lifetime==z.lifetime&&a.name==z.name&&a.old==z.old&&a.kind==z.kind&&
                      a.serial==z.serial&&a.h.tableId==z.h.tableId&&a.h.slot==z.h.slot&&a.h.generation==z.h.generation);
                if(flags[i])shadow.push_back(a.name);
            }
            CHECK(shadow==legacy);
        }
        const Names &submit=legacy;
        CHECK(&submit==&legacy && ok==(fault==Cut::None));
        if(!ok){
            CHECK(shadow.empty());
            if(fault==Cut::BeforeCopy)CHECK(blocks==at && seen==placed);
            if(fault==Cut::AfterCopy)CHECK(blocks==at+1 && seen==placed);
            if(fault==Cut::Special)CHECK(specials==at+1);
        }
        std::cout<<"rows="<<n<<" mask="<<mask<<" input="<<ledger.size()<<" cut="<<int(fault)<<" at="<<at
            <<" blocks="<<blocks<<" bytes="<<first*sizeof(buf[0])<<" placedB="<<placed*sizeof(U)
            <<" seen="<<seen<<" oldCount="<<submit.size()<<" shadowCount="<<shadow.size()
            <<" compare="<<ok<<" submit=old\n";
    }
};
int main(){
    static_assert(sizeof(T::ReadRow)==48&&sizeof(P::Identity)==48);
    std::cout<<"layout buffer="<<sizeof(std::array<T::ReadRow,32>)<<" positions="<<sizeof(std::array<U,32>)
             <<" stageEach="<<sizeof(Expected)<<" expectedEach="<<sizeof(Expected)<<" inputLedgerEach="<<sizeof(Expected)<<"\n";
    for(U n:{0,1,31,32,33,97,5000}){
        Input x(n,false);x.query(Route::Ordinary,1);
        if(n==5000)CHECK(x.prep.storage().mapCapacity==21572 && x.prep.storage().peakCapacity==35952);
    }
    for(U n:{0,31,32,33,97}){
        Input x(n,true);if(n>32)x.rehangAtBoundary();
        x.query(Route::Ordinary,1);x.query(Route::Ordinary,2);x.query(Route::Ordinary,3);
        for(Cut c:{Cut::BeforeCopy,Cut::AfterCopy})for(U j=0;j<(n+31)/32;++j){
            x.query(Route::Ordinary,1,c,j);x.query(Route::Ordinary,1);
        }
        for(U j=0;j<x.list.size()-n;++j){
            x.query(Route::Ordinary,1,Cut::Special,j);x.query(Route::Ordinary,1);
        }
        for(auto route:{Route::Light,Route::Probe,Route::Shadow,Route::Octree})x.query(route,3);
        x.list[0].data.bounds.centerY=9;x.query(Route::Ordinary,1);
    }
    std::cout<<"PASS grouped ordinary, synthetic route gate, no draw\n";
}
