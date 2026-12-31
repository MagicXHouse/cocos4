// Isolated startup and real empty scene. No generated JSB or Root.
#include "scene/RenderScene.h"
#include "scene/instance-table/InstanceTableStartup.h"
#include "scene/instance-table/SceneInstances.h"
#include <array>
#include <iostream>
#include <string>
#define TEST(e) do { if (!(e)) {std::cerr<<"FIRST line="<<__LINE__<<" required "<<#e<<"\n";return 1;} } while(false)
int main(int argc,char** argv) {
    namespace gate=cc::scene::instanceTableStartup;
    using S=cc::scene::SceneInstances;
    TEST(argc==2);
    const std::string key=argv[1];
    bool late=key.rfind("late-",0)==0;
    const auto which=late?key.substr(5):key;
    TEST(which=="Maintain" || which=="Verify" || which=="Off" || which=="no-request");
    auto requested=which=="Verify"?gate::Mode::Verify:which=="Maintain"?gate::Mode::Maintain:gate::Mode::Off;
    gate::Agreement peer{2,301202,1,true,requested,gate::Scope::StaticModels,true};
    gate::Bootstrap cfg{peer,true,true,true,true,true,true,true,true,gate::Octree::Disabled};
    const bool enabled=!late && requested!=gate::Mode::Off;
    TEST(gate::status().state==gate::State::Undecided);
    if(late || which=="no-request"){
        gate::closeWindow();
        TEST(gate::status().reason==gate::Reason::WindowClosed);
    }
    if(which!="no-request") TEST(gate::decideAtBootstrap(cfg,peer)==enabled);
    TEST(S::active()==enabled);
    if(!enabled){
        TEST(gate::status().state==gate::State::Disabled);
        TEST(gate::status().reason==(which=="Off" ?gate::Reason::ExplicitOff:gate::Reason::WindowClosed));
    }else TEST(gate::status().state==(which=="Maintain"?gate::State::Maintain:gate::State::Verify));
    auto reason=gate::status().reason;
    std::cout<<key<<" request="<<int(requested)<<" active="<<enabled<<" reason="<<int(reason)<<"\n";
    uint64_t previous=0;
    for(int i=0;i<2;i++){
        cc::scene::RenderScene scene;
        TEST(scene.initialize({"QA"}));TEST(scene.getModels().empty());
        S::constructed(scene);
        for(int j=0;j<3;j++){
            if(j==2) S::interrupt(&scene);
            TEST(S::sample(scene,j>0)==enabled);
            auto *ctx=S::current(scene);
            TEST(bool(ctx)==enabled);
            if(ctx){
                if(j==0){TEST(ctx->lifetime()>previous);previous=ctx->lifetime();}
                const auto m=ctx->metrics();
                TEST(ctx->lifetime()==previous&&m.requests==unsigned(j+1)&&m.batches==unsigned(j==2?2:1));
                TEST(!m.inspected&&!m.failures);
                std::cout<<i<<" life="<<previous<<" requests="<<m.requests<<" batches="<<m.batches<<"\n";
            }
        }
        S::close(scene);TEST(!S::current(scene));
    }
    TEST(S::active()==enabled);
    S::checkTree(true);TEST(!S::active());
    if(enabled)TEST(gate::status().state==gate::State::Stopped&&gate::status().reason==gate::Reason::SupportLost);
    for(auto next:{gate::Mode::Maintain,gate::Mode::Verify}){
        cfg.expected.mode=peer.mode=next;
        TEST(!gate::decideAtBootstrap(cfg,peer)&&!gate::status().active());
        TEST(gate::status().reason==(enabled?gate::Reason::SupportLost:reason));
    }
    std::cout<<"PASS "<<key<<" latched reason="<<int(gate::status().reason)<<"\n";
}
