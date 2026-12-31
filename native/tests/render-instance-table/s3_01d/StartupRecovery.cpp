#include "scene/instance-table/InstanceTableStartup.h"
#include "scene/instance-table/SceneInstances.h"
#include <cstdlib>
#include <iostream>
#include <string>
#define CHECK(x) do {if(!(x)){std::cerr<<"FIRST line="<<__LINE__<<" expected "<<#x<<"\n";std::exit(1);}} while(false)
int main(int argc,char **argv){
    CHECK(argc==2);
    const std::string name=argv[1];
#if CC_USE_RENDER_INSTANCE_TABLE
    using namespace cc::scene::instanceTableStartup;
    const Mode m=(name=="Verify"?Mode::Verify:name=="Maintain"?Mode::Maintain:Mode::Off);
    Agreement pair{2,301202,1,true,m,Scope::StaticModels,true};
    Bootstrap boot{pair,true,true,true,true,true,true,true,true,Octree::Disabled};
    CHECK(status().state==State::Undecided);
    if(name=="no-request")closeWindow();
    bool ok=decideAtBootstrap(boot,pair);
    if(m==Mode::Off){
        CHECK(!ok&&status().state==State::Disabled);
        CHECK(status().reason==(name=="no-request"?Reason::WindowClosed:Reason::ExplicitOff));
    }else{
        CHECK(cc::scene::SceneInstances::active());
        CHECK(ok&&status().active()&&status().state==(m==Mode::Verify?State::Verify:State::Maintain));
        CHECK(!decideAtBootstrap(boot,pair)&&status().active());
        #ifdef QA_SCENE_LINK
        cc::scene::SceneInstances::checkTree(true);
#else
        stop(Reason::SupportLost);
#endif
        CHECK(status().state==State::Stopped);
        stop(Reason::Capability);CHECK(status().reason==Reason::SupportLost);
    }
    boot.expected.mode=pair.mode=Mode::Verify;
    CHECK(!decideAtBootstrap(boot,pair)&&!status().active());
    std::cout<<"PASS "<<name<<" final="<<unsigned(status().state)<<" reason="<<unsigned(status().reason)<<" cannot-reactivate\n";
#else
    CHECK(name=="Off");std::cout<<"PASS compiled out, no active startup references\n";
#endif
}
