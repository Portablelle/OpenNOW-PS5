// SPDX-License-Identifier: GPL-3.0-or-later
#define main preview_entry
#include "../src/main.cpp"
#undef main
#include "../src/ui/font.hpp"
#include "../src/ui/artwork_disk.hpp"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <string>
#include <vector>

namespace { unsigned testButtons=0; bool testConnected=true; PS5_PadTouchData testTouch{};
PS5_PadVibration testMotors{};
int testVibrationMode=-1,testVibrationModeCalls=0,testVibrationModeRc=0;std::vector<std::string> testNotes;
decltype(PS5_PadData::rightStick) testRightStick{128,128}; decltype(PS5_PadData::analogButtons) testTriggers{}; }
extern "C" {
int sceUserServiceGetInitialUser(int* user) {*user=0;return 0;}
int scePadOpen(int,int,int,void*) {return 1;}
int scePadReadState(int,PS5_PadData* data) {data->connected=testConnected;data->buttons=testButtons;data->touch=testTouch;data->leftStick={128,128};data->rightStick=testRightStick;data->analogButtons=testTriggers;return 0;}
int scePadSetVibration(int,const PS5_PadVibration* value) {testMotors=*value;return 0;}
int scePadSetVibrationMode(int,int mode) {testVibrationMode=mode;++testVibrationModeCalls;return mode==3?testVibrationModeRc:0;}
void opennow_classic_note(const char* line) {testNotes.emplace_back(line);}
unsigned long long testNow=1000000;
void (*testMidFrame)()=nullptr; // runs while a frame is being drawn, after its copy of the published state
unsigned long long sceKernelGetProcessTime() {if(testMidFrame)testMidFrame();testNow+=16000;return testNow;}
}
opennow::Http::Http() noexcept=default;
opennow::Http::~Http()=default;
bool opennow::Http::resolves(void*,const char*) noexcept {return true;}
namespace { bool testHardware=false; }
namespace opennow::gpu {
bool settingsAvailable(const StreamSettings& settings) noexcept {
    return validateSettings(settings)==SettingsError::none&&(!settings.hardware()||(testHardware&&!(settings.hdr()&&settings.fps>90)));
}
StreamSettings bestSettings() noexcept {return testHardware?settingsFor(StreamProfile::native_hdr90):settingsFor(StreamProfile::quality);}
}

namespace {
void game(opennow::CloudView& view,unsigned i,const char* title,const char* store,bool owned) {
    auto& g=view.games[i];
    std::snprintf(g.id,sizeof(g.id),"%u",10+i+(view.page*100));
    std::snprintf(g.title,sizeof(g.title),"%s",title);
    std::snprintf(g.store,sizeof(g.store),"%s",store);
    g.owned=owned;
}
Screen current() {
    return opennow::ui::screenFor({published,publishedCloud,publishedLibrary,section,publishedStream,publishedSession,publishedStreamFailure,searchInput.open,detailOpen,publishedStartFailure});
}
int take(Request& request) {return takeCommand(request);}
bool noFetch(void*,const char*,unsigned char*,std::size_t,std::size_t& size,const std::atomic_bool&) noexcept {size=0;return false;}
int take() {Request request;return takeCommand(request);}
void textChecks(ps5::demo::Canvas& canvas) {
    using opennow::ui::Face;
    assert(opennow::ui::loadFonts());
    const std::string_view bad("A\xC3\x28" "B\xE2\x82" "\xF0\x9F\x98\x80" "\xED\xA0\x80",13);
    std::size_t at=0;unsigned count=0;char32_t points[16]{};
    while(at<bad.size()&&count<16)points[count++]=opennow::ui::nextCodepoint(bad,at);
    assert(count==8);
    assert(points[0]=='A'&&points[1]==0xFFFD&&points[2]=='('&&points[3]=='B'&&points[4]==0xFFFD);
    assert(points[6]==0x1F600&&points[count-1]==0xFFFD);
    const std::string_view title="Ultra Long Title: The Definitive Remastered Collector\xE2\x80\x99s Edition With Every Expansion \xE6\x97\xA5\xE6\x9C\xAC";
    const std::size_t prefix=opennow::ui::fittingPrefix(Face::black,30,title,216);
    assert(prefix>0&&prefix<title.size()&&opennow::ui::textWidth(Face::black,30,title.substr(0,prefix))<=216);
    const float drawn=opennow::ui::drawFitted(canvas,Face::black,104,96,300,title,600,ps5::demo::Color::white);
    assert(drawn<=601);
    assert(opennow::ui::drawWrapped(canvas,Face::black,30,0,0,34,title,216,4,ps5::demo::Color::white,255,false)==4);
    assert(opennow::ui::drawWrapped(canvas,Face::semibold,28,0,0,40,"Short",400,3,ps5::demo::Color::white,255,false)==1);
    assert(opennow::ui::textWidth(Face::mono,22,bad)>0);
}

void writeV1(const char* path,StreamProfile profile) {
    unsigned char record[16]{'O','N','S','T'};
    opennow::settingsFile::write32(record+4,1);
    opennow::settingsFile::write32(record+8,static_cast<std::uint32_t>(profile));
    opennow::settingsFile::write32(record+12,opennow::settingsFile::checksum(record,12));
    FILE* file=std::fopen(path,"wb");
    assert(file&&std::fwrite(record,1,sizeof(record),file)==sizeof(record));
    std::fclose(file);
}
void storeChecks() {
    using opennow::StreamSettings;
    auto tuned=StreamSettings{};
    tuned.controller_left_deadzone=12;tuned.controller_right_deadzone=17;
    tuned.vibration_intensity=35;tuned.mouse_sensitivity=180;tuned.persist_game_settings=false;
    assert(opennow::ui::changedRows(tuned,StreamSettings{})==
        (opennow::ui::controllerBit|opennow::ui::mouseBit|opennow::ui::persistenceBit));
    const auto tunedPreset=opennow::ui::presetFor(StreamProfile::smooth,tuned);
    assert(tunedPreset.controller_left_deadzone==12&&tunedPreset.controller_right_deadzone==17&&
        tunedPreset.vibration_intensity==35&&tunedPreset.mouse_sensitivity==180&&!tunedPreset.persist_game_settings);
    {   // Classic needs hardware decoding: refused before Save; Auto/WebRTC software and hardware Classic stay valid.
        auto software=opennow::settingsFor(StreamProfile::smooth);software.engine=opennow::StreamEngine::classic;
        assert(!software.hardware()&&!std::strcmp(opennow::ui::settingsProblem(software,true),"Classic engine needs hardware decoding"));
        software.engine=opennow::StreamEngine::automatic;assert(!opennow::ui::settingsProblem(software,true));
        software.engine=opennow::StreamEngine::webrtc;assert(!opennow::ui::settingsProblem(software,true));
        auto hardware=opennow::settingsFor(StreamProfile::native_4k120);hardware.engine=opennow::StreamEngine::classic;
        assert(!opennow::ui::settingsProblem(hardware,true));
    }
    {   // The account's plan caps what Settings offers; with no plan known only the decoder limits apply.
        using opennow::ui::StreamRow;
        auto uhd=opennow::settingsFor(StreamProfile::native_4k120);
        assert(opennow::ui::maxWidth(uhd)==3840&&opennow::ui::maxFps(uhd)==120&&opennow::ui::planAllows(uhd));
        opennow::ui::plan.loaded=true;opennow::ui::plan.profiles[0]={2560,1440,60};opennow::ui::plan.profiles[1]={1920,1080,60};opennow::ui::plan.profileCount=2;
        assert(opennow::ui::maxWidth(uhd)==2560&&opennow::ui::maxHeight(uhd)==1440&&opennow::ui::maxFps(uhd)==60&&!opennow::ui::planAllows(uhd));
        assert(!std::strcmp(opennow::ui::settingsProblem(uhd,true,&opennow::ui::plan),"Your GeForce NOW plan streams up to 2560\xC3\x97" "1440 at 60 FPS"));
        assert(!opennow::ui::settingsProblem(uhd,true)); // the worker leaves the plan to NVIDIA
        auto down=opennow::ui::stepCommon(uhd,StreamRow::resolution,-1);assert(down.width==2560&&down.height==1440);
        assert(opennow::ui::stepCommon(down,StreamRow::resolution,1).width==2560);
        down.fps=60;assert(opennow::ui::planAllows(down)&&!opennow::ui::settingsProblem(down,true,&opennow::ui::plan));
        assert(opennow::ui::stepCommon(down,StreamRow::fps,1).fps==60&&opennow::ui::stepValue(down,StreamRow::fps,1).fps==60);
        // Only a draft that changes size or frame rate is checked against the plan before Save.
        auto tuned=uhd;tuned.controller_left_deadzone=uhd.controller_left_deadzone+5;
        assert(!opennow::ui::planCheck(tuned,uhd)&&!opennow::ui::settingsProblem(tuned,true,opennow::ui::planCheck(tuned,uhd)));
        assert(opennow::ui::planCheck(down,uhd)==&opennow::ui::plan);
        auto faster=down;faster.fps=120;assert(opennow::ui::settingsProblem(faster,true,opennow::ui::planCheck(faster,down)));
        opennow::ui::plan={};
    }
    const char* path="build/host-tests/ui-store-settings.bin";
    std::remove(path);
    const auto available=opennow::gpu::settingsAvailable;
    const auto quality=opennow::settingsFor(StreamProfile::quality),smooth=opennow::settingsFor(StreamProfile::smooth);
    opennow::ui::StreamStore store;
    opennow::settingsFile::Saved file;
    store.load(path,quality,false,available);
    assert(!store.info.saved&&store.defaults==quality&&!store.artworkSaved&&store.info.revision==1);
    store.artwork(path,true);
    assert(opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded);
    assert(!file.hasSettings&&file.artworkCache&&file.settings==quality&&store.info.revision==1);
    const StreamSettings custom{1600,900,45,33000};
    assert(store.region(path,"EU-WEST")==0);
    store.save(path,custom,available);
    assert(store.defaults==custom&&store.info.revision==2&&store.info.saved);
    assert(opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded&&file.hasSettings&&file.settings==custom&&file.artworkCache);
    assert(!std::strcmp(file.region,"EU-WEST"));
    StreamSettings invalid=custom;invalid.width=1601;
    store.save(path,invalid,available);
    StreamSettings hardware=custom;hardware.mode=opennow::VideoMode::h264Hardware;hardware.network=opennow::NetworkPolicy::fixed;
    store.save(path,hardware,available);
    assert(store.defaults==custom&&store.info.revision==2);
    store.artwork(path,false);
    assert(opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded&&file.settings==custom&&file.hasSettings&&!file.artworkCache);
    assert(store.info.revision==2&&!store.info.cacheSaveError);
    {
        // A failed preference write is retried a bounded number of times, then on a new choice or retry().
        const char* missing="build/host-tests/no-such-folder/settings.bin";
        opennow::ui::StreamStore failing=store;
        for(unsigned i=0;i<5;++i)failing.confirmClose(missing,false);
        assert(failing.info.closeSaveError&&failing.confirmCloseSaved&&failing.closeRetry.attempts==opennow::ui::StreamStore::saveAttempts);
        failing.confirmClose(missing,true); // back to the saved value: nothing to write, no error left
        assert(!failing.info.closeSaveError&&failing.closeRetry.attempts==0);
        failing.confirmClose(missing,false);assert(failing.closeRetry.attempts==1);
        failing.retry();assert(failing.closeRetry.attempts==0);
        failing.confirmClose(path,false); // storage works again: saved at once
        assert(!failing.info.closeSaveError&&!failing.confirmCloseSaved&&failing.closeRetry.attempts==0);
        assert(opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded&&!file.confirmClose);
        for(unsigned i=0;i<4;++i)failing.artwork(missing,true);
        assert(failing.info.cacheSaveError&&!failing.artworkSaved&&failing.artworkRetry.attempts==opennow::ui::StreamStore::saveAttempts);
        failing.confirmClose(path,true);
        assert(opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded&&file.confirmClose&&!file.artworkCache);
        store=failing;store.artwork(path,false);assert(!store.info.cacheSaveError);
    }
    assert(*store.launch(true,smooth,available)==smooth&&*store.launch(false,smooth,available)==custom);
    assert(!store.launch(true,invalid,available)&&!store.launch(true,hardware,available)&&store.defaults==custom);
    const char* broken="build/host-tests/missing-ui-store-directory/settings.bin";
    store.reset(broken);
    assert(store.info.saveError&&store.defaults==custom&&store.info.revision==2&&store.info.saved);
    assert(store.saved.hasSettings&&store.saved.settings==custom);
    store.save(broken,smooth,available);
    assert(store.info.saveError&&store.defaults==custom&&store.info.revision==2);
    store.reset(path);
    assert(!store.info.saveError);
    assert(store.defaults==quality&&store.info.revision==3&&!store.info.saved);
    assert(opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded&&!file.hasSettings&&!file.artworkCache);
    assert(!std::strcmp(file.region,"EU-WEST"));
    assert(store.region(broken,"EU-CENTRAL")!=0&&!std::strcmp(store.saved.region,"EU-WEST"));
    {   // A partner's region never replaces the NVIDIA Global one, in either direction.
        const auto region=[&](const char* id){return std::string(opennow::settingsFile::regionForProvider(file,id));};
        const auto saved=[&]{return opennow::settingsFile::load(path,file)==opennow::settingsFile::Status::loaded;};
        assert(store.region(path,"Caucasus South","partner_A")==0&&saved());
        assert(region(opennow::defaultProviderId)=="EU-WEST"&&region("partner_A")=="Caucasus South"&&region("partner_B").empty());
        assert(store.region(path,"EU-CENTRAL")==0&&saved());
        assert(region(opennow::defaultProviderId)=="EU-CENTRAL"&&region("partner_A")=="Caucasus South");
        assert(store.region(path,"","partner_A")==0&&saved());
        assert(region(opennow::defaultProviderId)=="EU-CENTRAL"&&region("partner_A").empty());
    }
    writeV1(path,StreamProfile::smooth);
    store.load(path,quality,true,available);
    assert(store.info.saved&&!store.info.savedUnavailable&&store.defaults==smooth&&store.artworkSaved);
    writeV1(path,StreamProfile::native_hdr120);
    store.load(path,quality,true,available);
    assert(store.info.saved&&store.info.savedUnavailable&&store.defaults==quality);
    {
        opennow::settingsFile::Saved swapped;swapped.hasSettings=true;
        swapped.settings=opennow::settingsFor(StreamProfile::native_hdr120);swapped.settings.swap_cross_circle=true;
        opennow::setGameLanguage(swapped.settings.game_language,"ru_RU");
        assert(opennow::settingsFile::save(path,swapped)==0);
        store.load(path,quality,true,available);
        StreamSettings expected=quality;expected.swap_cross_circle=true;
        opennow::setGameLanguage(expected.game_language,"ru_RU");
        assert(store.info.savedUnavailable&&store.defaults==expected);
    }
    store.save(path,smooth,available);
    assert(!store.info.savedUnavailable&&store.defaults==smooth);
    std::remove(path);
}

bool scenarios(ps5::demo::Canvas& canvas) noexcept {
    textChecks(canvas);
    opennow::Http http;
    activeHttp=&http;
    published.state=State::authenticated;published.sessionSaved=true;
    publishedDefaults=opennow::gpu::bestSettings();publishedSettings.revision=1;
    const auto press=[&](unsigned buttons){testButtons=0;draw(canvas);testButtons=buttons;draw(canvas);};

    // Startup recovery has no previous launch: both advertised actions must work.
    publishedCloud.state=CloudState::failed;publishedCloud.launchError=true;
    assert(!hasLastLaunch&&current()==Screen::launchFailed);
    press(PS5_PAD_BUTTON_CROSS);assert(take()==15&&!http.cancelled);
    press(PS5_PAD_BUTTON_CIRCLE);assert(take()==19&&!http.cancelled);
    publishedCloud.launchError=false;

    publishedLibrary.state=CloudState::loading;publishedCloud.state=CloudState::catalog;
    for(unsigned i=0;i<14;++i){char name[32];std::snprintf(name,sizeof(name),"Browse Game %u",i);game(publishedCloud,i,name,"STEAM",i==3);}
    publishedCloud.count=14;publishedCloud.hasNext=true;publishedCloud.revision=1;
    testButtons=0;draw(canvas);
    assert(section==Section::library&&current()==Screen::catalogLoading);
    press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_OPTIONS);
    assert(command.load()==0&&!detailOpen&&!http.cancelled);

    publishedLibrary.state=CloudState::failed;std::snprintf(publishedLibrary.message,sizeof(publishedLibrary.message),"Library request failed (HTTP 503)");
    assert(current()==Screen::catalogError);
    {
        Request request;
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==12&&request.index==0);
    }
    publishedLibrary.state=CloudState::catalog;publishedLibrary.revision=1;publishedLibrary.hasNext=true;publishedLibrary.page=12;
    assert(current()==Screen::catalogEmpty);
    {
        Request request;
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==12&&request.index==13&&request.direction==1&&section==Section::library);
    }
    publishedLibrary.hasNext=false;publishedLibrary.page=0;
    assert(current()==Screen::catalogEmpty);
    press(PS5_PAD_BUTTON_CROSS);
    assert(section==Section::browse&&current()==Screen::grid&&command.load()==0);
    press(PS5_PAD_BUTTON_L1);
    assert(section==Section::library&&current()==Screen::catalogEmpty);

    const char* titles[][2]={{"Alpha","STEAM"},{"Beta","XBOX"},{"Dungeons II","XBOX"},{"Delta","EPIC"},{"Echo","GOG"},{"Foxtrot","UBISOFT"},{"Golf","STEAM"},{"Dungeons II","STEAM"}};
    for(unsigned i=0;i<8;++i)game(publishedLibrary,i,titles[i][0],titles[i][1],true);
    publishedLibrary.count=8;publishedLibrary.revision=2;
    testButtons=0;draw(canvas);
    assert(browsers[0].focus==0&&current()==Screen::grid);
    press(PS5_PAD_BUTTON_LEFT);assert(browsers[0].focus==0&&command.load()==0);
    press(PS5_PAD_BUTTON_UP);assert(browsers[0].focus==0&&command.load()==0);
    assert(opennow::ui::gridColumns(Section::library)==7&&opennow::ui::gridColumns(Section::browse)==10);
    // Dungeons II is on Xbox (2) and Steam (7): one poster in slot 2, so 7 posters fill one row.
    {
        unsigned entries[opennow::ui::maxGames];
        assert(opennow::ui::gameSlots(publishedLibrary,entries,opennow::ui::maxGames)==7&&entries[2]==2&&entries[3]==3&&entries[6]==6);
        assert(opennow::ui::gameSlot(publishedLibrary,7)==2&&opennow::ui::gameSlot(publishedLibrary,6)==6&&opennow::ui::gameSlot(publishedLibrary,8)==8);
        unsigned siblings[4];
        assert(opennow::ui::storeSiblings(publishedLibrary,2,siblings,4)==2&&siblings[0]==2&&siblings[1]==7);
    }
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==1);
    press(PS5_PAD_BUTTON_DOWN);assert(browsers[0].focus==1&&command.load()==0);
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==2);
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==3);
    press(PS5_PAD_BUTTON_LEFT);assert(browsers[0].focus==2);
    for(unsigned i=0;i<4;++i)press(PS5_PAD_BUTTON_RIGHT);
    assert(browsers[0].focus==6);
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==6&&command.load()==0);
    press(PS5_PAD_BUTTON_DOWN);assert(browsers[0].focus==6&&command.load()==0);
    // Focus on the Steam variant (as the detail page's store choice leaves it) moves from Dungeons II's poster.
    browsers[0].focus=7;
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==3);
    browsers[0].focus=7;
    press(PS5_PAD_BUTTON_LEFT);assert(browsers[0].focus==1);
    for(unsigned i=0;i<6;++i)press(PS5_PAD_BUTTON_LEFT);
    assert(browsers[0].focus==0);
    assert(command.load()==0&&!http.cancelled);

    press(PS5_PAD_BUTTON_L1|PS5_PAD_BUTTON_R1);
    assert(command.load()==0&&!http.cancelled);
    section=Section::library;testButtons=0;draw(canvas);

    {
        Request request;
        press(PS5_PAD_BUTTON_SQUARE);
        assert(take(request)==24&&request.index==0);
    }
    // While a library store sync is active, pressing Square on Library is ignored.
    publishedLibrarySync.stage=opennow::LibrarySyncStage::syncing;
    publishedLibrarySync.active=true;
    std::snprintf(publishedLibrarySync.message,sizeof(publishedLibrarySync.message),"Syncing Steam & Xbox (1/2)\xE2\x80\xA6");
    testButtons=0;draw(canvas);
    press(PS5_PAD_BUTTON_SQUARE);
    assert(command.load()==0);
    // Exercise non-active sync pill tones across grid and empty states.
    publishedLibrarySync.active=false;
    for(const auto stage:{opennow::LibrarySyncStage::done,opennow::LibrarySyncStage::partial,opennow::LibrarySyncStage::cooldown,opennow::LibrarySyncStage::failed}) {
        publishedLibrarySync.stage=stage;
        ++publishedLibrarySync.revision;
        std::snprintf(publishedLibrarySync.message,sizeof(publishedLibrarySync.message),"Library refreshed \xC2\xB7 Store sync on cooldown (42 sec)");
        testButtons=0;draw(canvas);
    }
    publishedLibrarySync={};
    ++publishedLibrarySync.revision;
    {   // A background refresh that inserts a game keeps the open details, and Cross names that game.
        const auto before=publishedLibrary;
        press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_CROSS);
        assert(detailOpen&&browsers[0].focus==1);
        for(unsigned i=before.count;i>0;--i)publishedLibrary.games[i]=before.games[i-1];
        game(publishedLibrary,0,"Aardvark","GOG",true);std::snprintf(publishedLibrary.games[0].id,sizeof(publishedLibrary.games[0].id),"999");
        ++publishedLibrary.count;++publishedLibrary.revision;
        testButtons=0;draw(canvas);
        assert(detailOpen&&browsers[0].focus==2);
        Request request;
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==5&&request.index==2&&!std::strcmp(request.gameId,before.games[1].id));
        // Gone from the list: the details close.
        press(PS5_PAD_BUTTON_CROSS);assert(detailOpen);
        const unsigned revision=publishedLibrary.revision;
        publishedLibrary=before;publishedLibrary.revision=revision+1;
        std::snprintf(publishedLibrary.games[1].id,sizeof(publishedLibrary.games[1].id),"998");
        testButtons=0;draw(canvas);assert(!detailOpen);
        publishedLibrary=before;publishedLibrary.revision=revision+2;
        testButtons=0;draw(canvas);
        // Dungeons II is on Xbox (2) and Steam (7): a refresh in the very next frame keeps the store just chosen.
        const auto refresh=[&]{++publishedLibrary.revision;testButtons=0;draw(canvas);};
        const auto savedChoices=storeChoices;storeChoices={};
        browsers[0].focus=2;testButtons=0;draw(canvas);
        testButtons=PS5_PAD_BUTTON_CROSS;draw(canvas);
        assert(detailOpen&&browsers[0].focus==2);
        testButtons=PS5_PAD_BUTTON_RIGHT;draw(canvas);
        assert(browsers[0].focus==7);
        refresh();assert(detailOpen&&browsers[0].focus==7);
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==5&&!std::strcmp(request.gameId,before.games[7].id));
        // The same when opening the details picks the remembered store (Steam) from the Xbox entry.
        browsers[0].focus=2;testButtons=0;draw(canvas);
        testButtons=PS5_PAD_BUTTON_CROSS;draw(canvas);
        assert(detailOpen&&browsers[0].focus==7);
        refresh();assert(detailOpen&&browsers[0].focus==7);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!detailOpen);
        storeChoices=savedChoices;
        hasLastLaunch=false;browsers[0].focus=0;
        testButtons=0;draw(canvas);
    }

    press(PS5_PAD_BUTTON_R1);
    assert(section==Section::browse&&browsers[1].focus==0&&browsers[0].focus==0&&current()==Screen::grid);
    for(unsigned i=0;i<13;++i)press(PS5_PAD_BUTTON_RIGHT);
    assert(browsers[1].focus==13&&command.load()==0);
    {
        Request request;
        press(PS5_PAD_BUTTON_RIGHT);
        assert(take(request)==7&&request.index==1&&browsers[1].target==1&&browsers[1].pending==1);
    }
    publishedLibrary.state=CloudState::loading;
    section=Section::library;
    assert(current()==Screen::grid);
    publishedLibrary.count=0;
    assert(current()==Screen::catalogLoading);
    publishedLibrary.count=8;publishedLibrary.state=CloudState::catalog;
    section=Section::browse;
    publishedCloud.state=CloudState::loading;
    testButtons=0;draw(canvas);
    press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_CROSS);
    assert(command.load()==0&&!detailOpen&&browsers[1].focus==13);
    publishedCloud.state=CloudState::failed;
    std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Catalog request failed (HTTP 502)");
    assert(current()==Screen::grid);
    {
        Request request;
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==7&&request.index==1&&!detailOpen);
    }
    publishedCloud.state=CloudState::catalog;publishedCloud.page=1;publishedCloud.hasNext=false;publishedCloud.count=5;
    for(unsigned i=0;i<5;++i){char name[32];std::snprintf(name,sizeof(name),"Second Page %u",i);game(publishedCloud,i,name,"EPIC",false);}
    publishedCloud.revision=2;
    testButtons=0;draw(canvas);
    assert(browsers[1].focus==0&&browsers[1].target==0);
    press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_RIGHT);
    assert(browsers[1].focus==4);
    press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_DOWN);
    assert(command.load()==0);
    press(PS5_PAD_BUTTON_UP);
    {
        Request request;
        assert(take(request)==7&&request.index==0&&request.direction==-1&&browsers[1].target==2);
    }
    publishedCloud.page=0;publishedCloud.hasNext=true;publishedCloud.count=14;
    for(unsigned i=0;i<14;++i){char name[32];std::snprintf(name,sizeof(name),"Browse Game %u",i);game(publishedCloud,i,name,"STEAM",i==3);}
    publishedCloud.revision=3;
    testButtons=0;draw(canvas);
    assert(browsers[1].focus==13);
    for(unsigned i=0;i<10;++i)press(PS5_PAD_BUTTON_LEFT);
    assert(browsers[1].focus==3);
    {
        Request request;
        press(PS5_PAD_BUTTON_SQUARE);
        assert(take(request)==7&&request.index==0&&browsers[1].target==0);
        publishedCloud.revision=4;std::swap(publishedCloud.games[3],publishedCloud.games[9]);
        testButtons=0;draw(canvas);
        assert(browsers[1].focus==9&&!std::strcmp(publishedCloud.games[browsers[1].focus].id,"13"));
    }

    press(PS5_PAD_BUTTON_L1);
    assert(section==Section::library&&browsers[0].focus==0);
    press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_RIGHT);
    press(PS5_PAD_BUTTON_CROSS);
    assert(detailOpen&&current()==Screen::detail&&detailSection==Section::library&&command.load()==0);
    press(PS5_PAD_BUTTON_CIRCLE);
    assert(!detailOpen&&command.load()==0&&!http.cancelled&&current()==Screen::grid);
    {
        // Dungeons II owned on Steam (7) only: Steam comes first and the detail page opens on it.
        publishedLibrary.games[2].owned=false;
        unsigned siblings[4];
        assert(opennow::ui::storeSiblings(publishedLibrary,2,siblings,4)==2&&siblings[0]==7&&siblings[1]==2);
        assert(opennow::ui::storeSiblings(publishedLibrary,7,siblings,4)==2&&siblings[0]==7&&siblings[1]==2);
        assert(browsers[0].focus==2&&!storeChoices.find("Dungeons II"));
        press(PS5_PAD_BUTTON_CROSS);assert(detailOpen&&browsers[0].focus==7);
        press(PS5_PAD_BUTTON_LEFT);assert(browsers[0].focus==7&&!storeChoices.find("Dungeons II"));
        // Picking Xbox is remembered: the poster opens on Xbox from then on.
        press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==2&&!std::strcmp(storeChoices.find("Dungeons II"),"XBOX"));
        press(PS5_PAD_BUTTON_CIRCLE);browsers[0].focus=7;
        press(PS5_PAD_BUTTON_CROSS);assert(detailOpen&&browsers[0].focus==2);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!detailOpen&&command.load()==0);
        publishedLibrary.games[2].owned=true;
        // The choice survives a relaunch through stores.bin; the most recent choice per title wins.
        char path[]="/tmp/opennow-stores-XXXXXX";
        const int fd=mkstemp(path);assert(fd>=0);close(fd);
        opennow::storeChoices::Choices saved,loaded;
        assert(saved.remember("Dungeons II","STEAM")&&saved.remember("Golf","EPIC")&&saved.remember("Dungeons II","XBOX"));
        assert(!saved.remember("Golf","EPIC")&&!saved.remember("Bad\tTitle","STEAM")&&!saved.remember("","STEAM"));
        assert(opennow::storeChoices::save(path,saved)==0&&opennow::storeChoices::load(path,loaded));
        assert(loaded.count==2&&!std::strcmp(loaded.find("Dungeons II"),"XBOX")&&!std::strcmp(loaded.find("Golf"),"EPIC")&&!loaded.find("Alpha"));
        assert(!std::strcmp(loaded.items[1].title,"Dungeons II"));
        for(unsigned i=0;i<200;++i){char title[32];std::snprintf(title,sizeof(title),"Game %u",i);assert(loaded.remember(title,"STEAM"));}
        assert(loaded.count==opennow::storeChoices::Choices::capacity&&!loaded.find("Dungeons II")&&loaded.find("Game 199")&&!loaded.find("Game 71")&&loaded.find("Game 72"));
        std::FILE* bad=std::fopen(path,"w");std::fputs("ONSC0\nSTEAM\tAlpha\n",bad);std::fclose(bad);
        assert(!opennow::storeChoices::load(path,loaded)&&loaded.count==0);
        std::remove(path);
        assert(!opennow::storeChoices::load(path,loaded)&&loaded.count==0);
    }
    press(PS5_PAD_BUTTON_CROSS);
    press(PS5_PAD_BUTTON_OPTIONS);press(PS5_PAD_BUTTON_SQUARE);press(PS5_PAD_BUTTON_R1);press(PS5_PAD_BUTTON_TRIANGLE);
    assert(command.load()==0&&detailOpen&&section==Section::library&&!searchInput.open);
    {
        using Stage=opennow::ui::HomeTile::Stage;
        assert(!detailAction&&publishedTile.stage==Stage::hidden&&!tileRunning.load());
        previewTileAvailable=true;
        testButtons=0;draw(canvas);
        assert(detailAction&&!std::strcmp(detailAction,"Add to Home Screen"));
        const unsigned focus=browsers[0].focus;
        press(PS5_PAD_BUTTON_TRIANGLE);
        assert(publishedTile.stage==Stage::working&&tileRunning.load()&&!tileCancel.load()&&command.load()==0);
        assert(!std::strcmp(publishedTile.game.id,publishedLibrary.games[focus].id)&&!std::strcmp(tileGame.id,publishedLibrary.games[focus].id));
        const unsigned revision=publishedTile.revision;
        press(PS5_PAD_BUTTON_TRIANGLE);press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_DOWN);
        assert(publishedTile.revision==revision&&browsers[0].focus==focus&&detailChoice==0&&command.load()==0&&detailOpen);
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(tileCancel.load()&&publishedTile.cancelling&&publishedTile.stage==Stage::working&&detailOpen&&!http.cancelled);
        press(PS5_PAD_BUTTON_CIRCLE);assert(detailOpen&&publishedTile.stage==Stage::working);
        publishedTile.stage=Stage::done;publishedTile.message="Tile creation cancelled.";++publishedTile.revision;tileRunning.store(false);
        press(PS5_PAD_BUTTON_LEFT);assert(browsers[0].focus==focus&&publishedTile.stage==Stage::done);
        press(PS5_PAD_BUTTON_CROSS);
        assert(publishedTile.stage==Stage::hidden&&detailOpen&&command.load()==0);
        press(PS5_PAD_BUTTON_TRIANGLE);assert(publishedTile.stage==Stage::working&&tileRunning.load()&&!tileCancel.load());
        publishedTile.stage=Stage::done;publishedTile.ok=true;++publishedTile.revision;tileRunning.store(false);
        press(PS5_PAD_BUTTON_CIRCLE);assert(publishedTile.stage==Stage::hidden&&detailOpen);
        previewTileAvailable=false;
        testButtons=0;draw(canvas);
        assert(!detailAction);
        press(PS5_PAD_BUTTON_TRIANGLE);assert(publishedTile.stage==Stage::hidden&&!tileRunning.load());
    }
    press(PS5_PAD_BUTTON_LEFT);assert(browsers[0].focus==2);
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==7);
    press(PS5_PAD_BUTTON_RIGHT);assert(browsers[0].focus==7);
    press(PS5_PAD_BUTTON_UP);assert(detailChoice==0);
    press(PS5_PAD_BUTTON_DOWN);assert(detailChoice==1&&command.load()==0);
    press(PS5_PAD_BUTTON_L1);assert(detailChoice==2&&command.load()==0);
    {
        Request launched;
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(launched)==5&&launched.index==7&&launched.source==1&&launched.hasSettings);
        assert(launched.settings==opennow::settingsFor(StreamProfile::smooth));
        assert(!detailOpen&&publishedDefaults==opennow::settingsFor(StreamProfile::quality)&&draft==publishedDefaults);
        press(PS5_PAD_BUTTON_CROSS);
        assert(detailChoice==0);
        press(PS5_PAD_BUTTON_DOWN);
        assert(launched.settings==opennow::settingsFor(StreamProfile::smooth)&&lastLaunch.settings==launched.settings);
        assert(command.load()==0&&detailChoice==1);
        submit(5,{1,0,1,true,opennow::settingsFor(StreamProfile::smooth)});
        submit(16,{-1,-1,1,true,opennow::settingsFor(StreamProfile::compatibility)});
        Request next;
        assert(take(next)==16&&next.index==-1&&next.hasSettings&&next.settings==opennow::settingsFor(StreamProfile::compatibility));
        assert(take(next)==0&&next.index==-1&&!next.hasSettings&&next.source==-1);
        submit(5,{4,1,1,true,opennow::settingsFor(StreamProfile::smooth)});
        command.store(10);
        assert(take(next)==10);
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(!detailOpen&&command.load()==0);
    }
    storeChecks();
    {
        const auto before=publishedCloud;
        opennow::StreamSettings unqualified=opennow::settingsFor(StreamProfile::native_4k120);
        rejectLaunch(publishedCloud,opennow::ui::settingsProblem(unqualified,opennow::gpu::settingsAvailable(unqualified)),publishedLibrary.games[7]);
        assert(current()==Screen::launchFailed&&publishedCloud.launchError&&publishedCloud.state==CloudState::catalog);
        assert(!std::strcmp(publishedCloud.current.title,publishedLibrary.games[7].title)&&std::strstr(publishedCloud.message,"Not qualified"));
        testButtons=0;draw(canvas);
        // The report names the provider the player is signed in with.
        std::snprintf(published.providerName,sizeof(published.providerName),"GFN.AM");
        press(PS5_PAD_BUTTON_TRIANGLE);
        assert(reportJob.task==ReportTask::send&&!std::strcmp(reportJob.provider,"GFN.AM"));
        published.providerName[0]=0;
        press(PS5_PAD_BUTTON_CIRCLE);assert(take()==19);
        publishedCloud=before;
    }

    press(PS5_PAD_BUTTON_TRIANGLE);
    assert(searchInput.open&&section==Section::browse&&current()==Screen::search);
    press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_CROSS);
    assert(!std::strcmp(searchInput.text,"W"));
    press(PS5_PAD_BUTTON_SQUARE);assert(!*searchInput.text);
    press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_OPTIONS);
    assert(take()==8&&!searchInput.open&&!std::strcmp(pendingSearch,"W")&&browsers[1].target==1);
    press(PS5_PAD_BUTTON_TRIANGLE);
    press(PS5_PAD_BUTTON_CIRCLE);
    assert(!searchInput.open&&command.load()==0&&!http.cancelled);

    press(PS5_PAD_BUTTON_R1);
    assert(section==Section::settings&&current()==Screen::settings&&!settingsContent);
    press(PS5_PAD_BUTTON_R1);assert(section==Section::settings);
    press(PS5_PAD_BUTTON_DOWN);assert(settingsPane==SettingsPane::display);
    {
        const auto quality=opennow::settingsFor(StreamProfile::quality);
        assert(opennow::ui::settingsRows(SettingsPane::display)==2);
        assert(draft==quality&&draft.audio_mode==opennow::audio::Mode::stereo);
        // Audio channels: Auto, Stereo, 5.1, 7.1 on the d-pad; Square reverts, nothing is sent.
        press(PS5_PAD_BUTTON_RIGHT);assert(settingsContent&&settingsRow==0&&draft==quality&&command.load()==0);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.audio_mode==opennow::audio::Mode::surround51&&command.load()==0);
        press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_RIGHT);assert(draft.audio_mode==opennow::audio::Mode::surround71);
        for(int i=0;i<4;++i)press(PS5_PAD_BUTTON_LEFT);
        assert(draft.audio_mode==opennow::audio::Mode::automatic);
        testButtons=0;draw(canvas);
        press(PS5_PAD_BUTTON_SQUARE);assert(draft==quality);
        // Speaker test row: the host preview has no audio port, so Cross changes nothing.
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==1);
        press(PS5_PAD_BUTTON_CROSS);assert(draft==quality&&command.load()==0);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent&&draft==quality&&command.load()==0);
        testButtons=0;draw(canvas);
        using opennow::ui::ControllerRow;
        press(PS5_PAD_BUTTON_DOWN);assert(settingsPane==SettingsPane::controller);
        assert(opennow::ui::settingsRows(SettingsPane::controller)==static_cast<unsigned>(ControllerRow::count));
        press(PS5_PAD_BUTTON_RIGHT);assert(settingsContent&&settingsRow==0&&draft.controller_left_deadzone==5);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.controller_left_deadzone==6&&publishedDefaults.controller_left_deadzone==5);
        press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_LEFT);assert(draft.controller_left_deadzone==4);
        for(unsigned i=0;i<60;++i)press(PS5_PAD_BUTTON_RIGHT);
        assert(draft.controller_left_deadzone==50);
        press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_DOWN);
        press(PS5_PAD_BUTTON_LEFT);assert(draft.vibration_intensity==90&&draft.controller_right_deadzone==5);
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==3);
        for(unsigned i=0;i<40;++i)press(PS5_PAD_BUTTON_LEFT);
        assert(draft.mouse_sensitivity==10);
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==static_cast<unsigned>(ControllerRow::persistGameSettings));
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==static_cast<unsigned>(ControllerRow::inGameLanguage));
        assert(opennow::ui::textWidth(opennow::ui::Face::semibold,16,opennow::ui::gameLanguageHint)<=opennow::ui::gameLanguageTextWidth);
        {
            publishedLanguages={};
            publishedLanguages.loaded=true;
            publishedLanguages.count=3;
            std::snprintf(publishedLanguages.items[0],opennow::gameLanguageSize,"en_US");
            std::snprintf(publishedLanguages.items[1],opennow::gameLanguageSize,"ru_RU");
            std::snprintf(publishedLanguages.items[2],opennow::gameLanguageSize,"de_DE");
            testButtons=0;draw(canvas);
            assert(!*draft.game_language);
            press(PS5_PAD_BUTTON_RIGHT);assert(!std::strcmp(draft.game_language,"ru_RU"));
            assert(opennow::ui::changedRows(draft,publishedDefaults)&opennow::ui::gameLanguageBit);
            press(PS5_PAD_BUTTON_RIGHT);assert(!std::strcmp(draft.game_language,"de_DE"));
            press(PS5_PAD_BUTTON_RIGHT);assert(!*draft.game_language);
            press(PS5_PAD_BUTTON_LEFT);assert(!std::strcmp(draft.game_language,"de_DE"));
            press(PS5_PAD_BUTTON_R1);assert(!*draft.game_language); // (2 + 10) % 3 == 0 (en_US)
            press(PS5_PAD_BUTTON_L1);assert(!std::strcmp(draft.game_language,"de_DE")); // (0 - 10) mod 3 == 2
            press(PS5_PAD_BUTTON_RIGHT);assert(!*draft.game_language);
            assert(!(opennow::ui::changedRows(draft,publishedDefaults)&opennow::ui::gameLanguageBit));
            press(PS5_PAD_BUTTON_CROSS);assert(take()==25);
            // Without the list only en_US and the saved code are offered: a jump of 10 lands back on the saved code.
            publishedLanguages={};
            opennow::setGameLanguage(draft.game_language,"ru_RU");
            press(PS5_PAD_BUTTON_R1);assert(!std::strcmp(draft.game_language,"ru_RU"));
            press(PS5_PAD_BUTTON_L1);assert(!std::strcmp(draft.game_language,"ru_RU"));
            press(PS5_PAD_BUTTON_LEFT);assert(!*draft.game_language);
        }
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==static_cast<unsigned>(ControllerRow::swapCrossCircle));
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==static_cast<unsigned>(ControllerRow::touchpadSelect));
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==static_cast<unsigned>(ControllerRow::testVibration));
        press(PS5_PAD_BUTTON_DOWN);assert(settingsRow==static_cast<unsigned>(ControllerRow::testVibration));
        {
            // Test vibration: Cross plays a full-strength pulse through scePadSetVibration for
            // 500 ms, in the mode set at pad open; the draft does not change, no mode is set again.
            const auto before=draft;
            press(PS5_PAD_BUTTON_CROSS);
            assert(testMotors.large_motor==255&&testMotors.small_motor==255&&draft==before&&!vibrationTestStatus[0]);
            testButtons=0;draw(canvas);assert(testMotors.large_motor==255);
            testNow+=500000;draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
            press(PS5_PAD_BUTTON_CROSS);assert(testMotors.large_motor==255);
            testNow+=500000;testButtons=0;draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
            assert(command.load()==0&&draft==before&&testVibrationMode==3&&testVibrationModeCalls==1);
        }
        press(PS5_PAD_BUTTON_UP);assert(settingsRow==static_cast<unsigned>(ControllerRow::touchpadSelect));
        assert(draft.touchpad_select);
        press(PS5_PAD_BUTTON_CROSS);assert(!draft.touchpad_select);
        assert(opennow::ui::changedRows(draft,publishedDefaults)&opennow::ui::touchpadBit);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.touchpad_select);
        press(PS5_PAD_BUTTON_LEFT);assert(!draft.touchpad_select);
        press(PS5_PAD_BUTTON_CROSS);assert(draft.touchpad_select);
        press(PS5_PAD_BUTTON_UP);assert(settingsRow==static_cast<unsigned>(ControllerRow::swapCrossCircle));
        assert(!draft.swap_cross_circle);
        press(PS5_PAD_BUTTON_CROSS);assert(draft.swap_cross_circle);
        assert(opennow::ui::changedRows(draft,publishedDefaults)&opennow::ui::buttonSwapBit);
        press(PS5_PAD_BUTTON_LEFT);assert(!draft.swap_cross_circle);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.swap_cross_circle);
        press(PS5_PAD_BUTTON_CROSS);assert(!draft.swap_cross_circle);
        press(PS5_PAD_BUTTON_UP);assert(settingsRow==static_cast<unsigned>(ControllerRow::inGameLanguage));
        press(PS5_PAD_BUTTON_UP);assert(settingsRow==static_cast<unsigned>(ControllerRow::persistGameSettings));
        press(PS5_PAD_BUTTON_CROSS);assert(!draft.persist_game_settings);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.persist_game_settings);
        press(PS5_PAD_BUTTON_LEFT);assert(!draft.persist_game_settings);
        assert(opennow::ui::changedRows(draft,publishedDefaults)==(opennow::ui::controllerBit|opennow::ui::mouseBit|opennow::ui::persistenceBit));
        testButtons=0;draw(canvas);
        assert(command.load()==0);
        {
            Request request;
            press(PS5_PAD_BUTTON_OPTIONS);
            assert(take(request)==16&&request.hasSettings&&request.settings==draft);
            assert(request.settings.controller_left_deadzone==50&&request.settings.vibration_intensity==90&&
                   request.settings.mouse_sensitivity==10&&!request.settings.persist_game_settings);
        }
        press(PS5_PAD_BUTTON_SQUARE);assert(draft==quality&&command.load()==0);
        press(PS5_PAD_BUTTON_OPTIONS);assert(command.load()==0);
        press(PS5_PAD_BUTTON_UP);press(PS5_PAD_BUTTON_RIGHT);
        assert(draft.vibration_intensity==100&&draft.mouse_sensitivity==110);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent&&draft.mouse_sensitivity==110);
        press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_SQUARE);assert(draft==quality);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent&&command.load()==0&&draft==quality);
        artworkWanted=true;
        press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_LEFT);
        assert(!artworkWanted&&command.load()==0);
        press(PS5_PAD_BUTTON_CROSS);assert(artworkWanted);
        press(PS5_PAD_BUTTON_CIRCLE);press(PS5_PAD_BUTTON_UP);press(PS5_PAD_BUTTON_UP);
        assert(opennow::ui::presetFor(StreamProfile::compatibility,draft).audio_mode==draft.audio_mode);
        assert(draft==quality&&settingsPane==SettingsPane::display&&!settingsContent);
    }
    press(PS5_PAD_BUTTON_UP);assert(settingsPane==SettingsPane::stream);
    press(PS5_PAD_BUTTON_RIGHT);assert(settingsContent&&settingsRow==0);
    {
        using opennow::ui::StreamRow;
        using opennow::StreamSettings;
        const auto row=[&](StreamRow target){while(settingsRow>static_cast<unsigned>(target))press(PS5_PAD_BUTTON_UP);while(settingsRow<static_cast<unsigned>(target))press(PS5_PAD_BUTTON_DOWN);};
        const auto ack=[&](const StreamSettings& saved){publishedDefaults=saved;++publishedSettings.revision;testButtons=0;draw(canvas);};
        Request request;
        const auto quality=opennow::settingsFor(StreamProfile::quality),smooth=opennow::settingsFor(StreamProfile::smooth);
        assert(draft==quality);
        press(PS5_PAD_BUTTON_RIGHT);
        assert(draft==smooth&&command.load()==0&&publishedDefaults==quality);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent);
        press(PS5_PAD_BUTTON_L1);assert(section==Section::browse);
        press(PS5_PAD_BUTTON_R1);assert(section==Section::settings&&draft==smooth);
        press(PS5_PAD_BUTTON_RIGHT);assert(settingsContent&&settingsRow==0);
        press(PS5_PAD_BUTTON_OPTIONS);
        assert(take(request)==16&&request.hasSettings&&request.settings==smooth);
        ack(smooth);
        assert(draft==smooth&&!opennow::ui::changedRows(draft,publishedDefaults));
        press(PS5_PAD_BUTTON_OPTIONS);assert(command.load()==0);

        row(StreamRow::fps);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.fps==60);
        press(PS5_PAD_BUTTON_LEFT);assert(draft.fps==59);
        press(PS5_PAD_BUTTON_L1);assert(draft.fps==30);
        press(PS5_PAD_BUTTON_R1);press(PS5_PAD_BUTTON_R1);assert(draft.fps==60);
        press(PS5_PAD_BUTTON_LEFT);
        press(PS5_PAD_BUTTON_OPTIONS);
        assert(take(request)==16&&request.settings.fps==59);
        publishedSettings.saveError=5;testButtons=0;draw(canvas);
        assert(draft.fps==59&&publishedDefaults==smooth);
        publishedSettings.saveError=0;
        press(PS5_PAD_BUTTON_SQUARE);assert(draft==smooth);

        row(StreamRow::bitrate);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.bitrate_kbps==21000);
        press(PS5_PAD_BUTTON_R1);assert(draft.bitrate_kbps==25000);
        press(PS5_PAD_BUTTON_CROSS);assert(numberEdit.open()&&numberEdit.row==StreamRow::bitrate);
        press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_UP);
        press(PS5_PAD_BUTTON_CROSS);assert(numberEdit.open()&&draft.bitrate_kbps==25000);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!numberEdit.open()&&settingsContent&&draft.bitrate_kbps==25000);
        press(PS5_PAD_BUTTON_SQUARE);

        row(StreamRow::resolution);
        press(PS5_PAD_BUTTON_CROSS);assert(numberEdit.open()&&numberEdit.cursor==7&&!std::strcmp(numberEdit.digits,"12800720"));
        press(PS5_PAD_BUTTON_UP);assert(!std::strcmp(numberEdit.digits,"12800721"));
        press(PS5_PAD_BUTTON_CROSS);assert(numberEdit.open()&&draft==smooth);
        press(PS5_PAD_BUTTON_R1);assert(!std::strcmp(numberEdit.digits,"16000900"));
        press(PS5_PAD_BUTTON_R1);press(PS5_PAD_BUTTON_R1);assert(!std::strcmp(numberEdit.digits,"19201080"));
        press(PS5_PAD_BUTTON_L1);press(PS5_PAD_BUTTON_CROSS);
        assert(!numberEdit.open()&&draft.width==1600&&draft.height==900);
        press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_LEFT);
        press(PS5_PAD_BUTTON_UP);assert(numberEdit.cursor==4&&!std::strcmp(numberEdit.digits,"16001900"));
        press(PS5_PAD_BUTTON_CROSS);assert(numberEdit.open());
        press(PS5_PAD_BUTTON_L1);assert(numberEdit.open());
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(draft.width==1600&&draft.height==900);
        draft.width=1601;
        press(PS5_PAD_BUTTON_OPTIONS);assert(command.load()==0);
        draft.width=1600;draft.mode=opennow::VideoMode::h264Hardware;draft.network=opennow::NetworkPolicy::fixed;
        press(PS5_PAD_BUTTON_OPTIONS);assert(command.load()==0);
        press(PS5_PAD_BUTTON_SQUARE);assert(draft==smooth);

        row(StreamRow::decoding);
        press(PS5_PAD_BUTTON_LEFT);assert(!draft.hardware()&&!confirmFixed);
        testHardware=true;
        const auto experimental=opennow::settingsFor(StreamProfile::experimental);
        draft=experimental;
        press(PS5_PAD_BUTTON_LEFT);
        assert(confirmFixed&&draft==experimental&&proposal.mode==opennow::VideoMode::h264Hardware&&proposal.network==opennow::NetworkPolicy::fixed);
        press(PS5_PAD_BUTTON_OPTIONS);press(PS5_PAD_BUTTON_SQUARE);press(PS5_PAD_BUTTON_DOWN);
        assert(confirmFixed&&draft==experimental&&command.load()==0&&settingsRow==static_cast<unsigned>(StreamRow::decoding));
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(!confirmFixed&&draft==experimental&&settingsContent);
        press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_CROSS);
        assert(!confirmFixed&&draft.mode==opennow::VideoMode::h264Hardware&&draft.network==opennow::NetworkPolicy::fixed);
        assert(draft.width==1920&&draft.height==1080&&draft.fps==60&&draft.bitrate_kbps==75000);
        press(PS5_PAD_BUTTON_RIGHT);assert(!draft.hardware()&&adjusted==0);
        press(PS5_PAD_BUTTON_LEFT);assert(!confirmFixed&&draft.mode==opennow::VideoMode::h264Hardware);
        row(StreamRow::codec);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.mode==opennow::VideoMode::hevcMain10SdrHardware);
        row(StreamRow::hdr);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.mode==opennow::VideoMode::hevcMain10HdrHardware);
        draft.network=opennow::NetworkPolicy::adaptive;
        row(StreamRow::codec);
        press(PS5_PAD_BUTTON_LEFT);assert(confirmFixed&&draft.hdr());
        press(PS5_PAD_BUTTON_CIRCLE);assert(draft.hdr()&&draft.network==opennow::NetworkPolicy::adaptive);
        row(StreamRow::decoding);
        press(PS5_PAD_BUTTON_RIGHT);
        assert(draft.mode==opennow::VideoMode::h264Software&&adjusted==2);
        draft=opennow::settingsFor(StreamProfile::native_4k120);
        press(PS5_PAD_BUTTON_RIGHT);
        assert(draft.mode==opennow::VideoMode::h264Software&&draft.width==1920&&draft.height==1080&&draft.fps==60&&adjusted==3);
        assert(publishedDefaults==smooth&&command.load()==0);
        draft=opennow::settingsFor(StreamProfile::native_hdr120);
        press(PS5_PAD_BUTTON_OPTIONS);assert(command.load()==0);
        draft.fps=90;
        press(PS5_PAD_BUTTON_OPTIONS);
        assert(take(request)==16&&request.settings==opennow::settingsFor(StreamProfile::native_hdr90));
        press(PS5_PAD_BUTTON_SQUARE);
        testHardware=false;

        row(StreamRow::reset);
        press(PS5_PAD_BUTTON_CROSS);assert(take()==17);
        ack(quality);
        assert(draft==quality);
    }
    press(PS5_PAD_BUTTON_L1);assert(section==Section::settings);
    press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent&&command.load()==0&&!http.cancelled);
    {
        static opennow::art::Cache cacheArt(noFetch,nullptr);
        artCache=&cacheArt;
        draft.fps=55;
        const unsigned revision=publishedSettings.revision;
        press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_DOWN);assert(settingsPane==SettingsPane::cache);
        press(PS5_PAD_BUTTON_RIGHT);assert(settingsContent&&settingsRow==0);
        press(PS5_PAD_BUTTON_LEFT);assert(!artworkWanted&&settingsContent);
        press(PS5_PAD_BUTTON_CROSS);assert(artworkWanted);
        press(PS5_PAD_BUTTON_LEFT);assert(!artworkWanted);
        assert(command.load()==0&&draft.fps==55&&publishedSettings.revision==revision);
        press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_CROSS);assert(confirmClear);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!confirmClear&&settingsContent);
        confirmClear=true;press(PS5_PAD_BUTTON_CROSS);assert(!confirmClear&&settingsContent&&command.load()==0);
        press(PS5_PAD_BUTTON_UP);press(PS5_PAD_BUTTON_RIGHT);assert(artworkWanted);
        press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent);
        artCache=nullptr;
        press(PS5_PAD_BUTTON_UP);press(PS5_PAD_BUTTON_UP);press(PS5_PAD_BUTTON_UP);
        press(PS5_PAD_BUTTON_RIGHT);assert(draft.fps==55);
        press(PS5_PAD_BUTTON_SQUARE);assert(draft==opennow::settingsFor(StreamProfile::quality));
        press(PS5_PAD_BUTTON_CIRCLE);
    }
    {
        namespace fs=std::filesystem;
        const fs::path parent="build/host-tests/ui-cache-parent",root=parent/"artwork",sentinel=parent/"settings.bin";
        fs::remove_all(parent);fs::create_directories(root);
        {std::FILE* file=std::fopen(sentinel.c_str(),"wb");assert(file&&std::fputs("keep",file)>=0);std::fclose(file);}
        {
            opennow::art::DiskCache disk(root.c_str());
            std::vector<unsigned char> scratch(opennow::art::DiskCache::slotBytes),data(4096,0x5a);
            disk.initialize(scratch.data(),scratch.size());
            disk.put("https://img.nvidiagrid.net/apps/1/ZZ/GAME_BOX_ART_01_test.jpg;f=jpg;w=272",0,data.data(),data.size());
            assert(disk.available()&&disk.count()==1);
        }
        static opennow::art::Cache disabled(noFetch,nullptr,root.c_str());
        disabled.setDiskEnabled(false);
        while(disabled.step()){}
        auto stats=disabled.diskStats();
        assert(!stats.enabled&&!stats.available&&!stats.busy&&stats.count==0);
        artCache=&disabled;artworkWanted=false;
        settingsPane=SettingsPane::cache;settingsContent=true;settingsRow=1;
        press(PS5_PAD_BUTTON_CROSS);assert(confirmClear);
        press(PS5_PAD_BUTTON_CROSS);assert(!confirmClear&&settingsContent);
        while(disabled.step()){}
        stats=disabled.diskStats();
        assert(!stats.enabled&&!stats.busy&&!stats.error&&!artworkWanted);
        opennow::art::DiskCache check(root.c_str());
        std::vector<unsigned char> scratch(opennow::art::DiskCache::slotBytes);
        check.initialize(scratch.data(),scratch.size());
        assert(check.available()&&check.count()==0);
        char kept[8]{};
        {std::FILE* file=std::fopen(sentinel.c_str(),"rb");assert(file&&std::fread(kept,1,sizeof(kept),file)==4);std::fclose(file);}
        assert(!std::strcmp(kept,"keep"));
        testButtons=0;draw(canvas);
        artCache=nullptr;artworkWanted=true;
        settingsPane=SettingsPane::stream;settingsContent=false;settingsRow=0;
        testButtons=0;draw(canvas);
        fs::remove_all(parent);
    }
    for(unsigned i=0;i<4;++i)press(PS5_PAD_BUTTON_DOWN);
    assert(settingsPane==SettingsPane::account);
    press(PS5_PAD_BUTTON_CROSS);assert(settingsContent&&settingsRow==0);
    press(PS5_PAD_BUTTON_CROSS);assert(confirmSignOut&&command.load()==0);
    press(PS5_PAD_BUTTON_L1);press(PS5_PAD_BUTTON_TRIANGLE);press(PS5_PAD_BUTTON_OPTIONS);
    assert(confirmSignOut&&section==Section::settings&&command.load()==0);
    press(PS5_PAD_BUTTON_CIRCLE);assert(!confirmSignOut&&settingsContent&&command.load()==0&&!http.cancelled);
    press(PS5_PAD_BUTTON_CROSS);assert(confirmSignOut);
    press(PS5_PAD_BUTTON_CROSS);
    assert(take()==11&&http.cancelled&&!confirmSignOut);
    http.cancelled=false;
    // Circle asks before closing: Circle again cancels, Cross closes.
    press(PS5_PAD_BUTTON_CIRCLE);
    assert(confirmClose&&command.load()==0&&!http.cancelled);
    press(PS5_PAD_BUTTON_CIRCLE);
    assert(!confirmClose&&command.load()==0);
    press(PS5_PAD_BUTTON_CIRCLE);assert(confirmClose);
    press(PS5_PAD_BUTTON_CROSS);
    assert(take()==10&&http.cancelled&&!confirmClose&&closeConfirmWanted);
    http.cancelled=false;
    section=Section::library;

    static opennow::art::Cache testArt(noFetch,nullptr);
    artCache=&testArt;
    testButtons=0;draw(canvas);
    assert(!testArt.paused());
    publishedCloud.state=CloudState::starting;
    testButtons=0;draw(canvas);
    assert(testArt.paused());
    assert(current()==Screen::launching);
    press(PS5_PAD_BUTTON_OPTIONS);press(PS5_PAD_BUTTON_L1);
    assert(command.load()==0&&section==Section::library);
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;
    publishedSession=true;publishedCloud.state=CloudState::queued;publishedCloud.queuePosition=4;
    press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_R1);
    assert(command.load()==0&&!detailOpen&&section==Section::library);
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;
    publishedCloud.state=CloudState::ready;
    assert(current()==Screen::connecting);
    {
        // Launch screen copy follows the lit step: setup step 1 without a position is a wait for a rig.
        using opennow::ui::launchCopy;
        opennow::CloudView v;v.state=CloudState::starting;
        assert(launchCopy(v,false).active==0&&!std::strcmp(launchCopy(v,false).head,"Starting your session"));
        // A session left running by a closed app: the same first step, told as a resume.
        v.resuming=true;
        assert(launchCopy(v,false).active==0&&!std::strcmp(launchCopy(v,false).head,"Resuming your session")&&std::strstr(launchCopy(v,false).text,"still running"));
        v.resuming=false;
        v.state=CloudState::queued;v.queuePosition=4;v.setupStep=1;
        assert(launchCopy(v,false).active==1&&std::strstr(launchCopy(v,false).head,"in line")&&std::strstr(launchCopy(v,false).text,"put the controller down"));
        v.queuePosition=-1;
        assert(launchCopy(v,false).active==1&&!std::strcmp(launchCopy(v,false).head,"Waiting for a rig")&&std::strstr(launchCopy(v,false).text,"finding a cloud rig"));
        v.setupStep=3;
        assert(launchCopy(v,false).active==2&&!std::strcmp(launchCopy(v,false).head,"Preparing your game")&&std::strstr(launchCopy(v,false).text,"getting the server ready"));
        v.setupStep=-1;
        assert(launchCopy(v,false).active==2&&!std::strcmp(launchCopy(v,false).head,"Almost ready"));
        v.state=CloudState::ready;
        assert(launchCopy(v,true).active==3&&!std::strcmp(launchCopy(v,true).head,"Connecting stream"));
    }
    publishedCloud.state=CloudState::failed;
    // The stream dropped and the session is still held: Cross resumes it, Options + touchpad ends it.
    publishedStreamFailure=true;
    assert(current()==Screen::streamEnded);
    press(PS5_PAD_BUTTON_CROSS);
    assert(take()==23&&!http.cancelled);
    press(PS5_PAD_BUTTON_SQUARE);
    assert(command.load()==0);
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD|PS5_PAD_BUTTON_CROSS);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;
    // A stream that never started has nothing to resume: a failed launch, with End session only.
    publishedStartFailure=true;
    assert(current()==Screen::launchFailed);
    press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_SQUARE);
    assert(command.load()==0);
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;
    publishedCloud.stopFailed=true;
    assert(current()==Screen::cleanupFailed);
    publishedCloud.stopFailed=false;publishedStartFailure=false;
    assert(current()==Screen::streamEnded);
    // The resume then runs behind the launch screen, even before the failure is cleared.
    publishedCloud.state=CloudState::starting;
    assert(current()==Screen::launching);
    // Only a stop that failed is a failed cleanup, whatever ended the stream; Resume is not offered there.
    publishedCloud.state=CloudState::failed;publishedCloud.stopFailed=true;
    assert(current()==Screen::cleanupFailed);
    press(PS5_PAD_BUTTON_CROSS);
    assert(command.load()==0);
    publishedStreamFailure=false;
    assert(current()==Screen::cleanupFailed);
    // A held session that could not start or resume was never asked to end.
    publishedCloud.stopFailed=false;
    assert(current()==Screen::launchFailed);
    press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_TRIANGLE);
    assert(command.load()==0&&!searchInput.open);
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;
    press(PS5_PAD_BUTTON_CIRCLE);press(PS5_PAD_BUTTON_CROSS);
    assert(take()==10&&http.cancelled);
    http.cancelled=false;publishedSession=false;

    publishedCloud.launchError=true;
    assert(current()==Screen::launchFailed);
    {
        Request request;
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==5&&request.index==7&&request.source==1);
        press(PS5_PAD_BUTTON_L1);press(PS5_PAD_BUTTON_TRIANGLE);
        assert(command.load()==0&&section==Section::library);
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(take()==19&&!http.cancelled);
    }
    publishedCloud.launchError=false;publishedCloud.state=CloudState::catalog;
    publishedStreamFailure=true;publishedStartFailure=true;
    assert(current()==Screen::launchFailed); // its session ended: Try again or Back
    publishedStartFailure=false;
    assert(current()==Screen::streamEnded);
    {
        Request request;
        press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_L1);
        assert(command.load()==0&&section==Section::library);
        press(PS5_PAD_BUTTON_CROSS);
        assert(take(request)==5&&request.index==7&&request.source==1);
        press(PS5_PAD_BUTTON_SQUARE);
        assert(take()==15);
    }
    publishedStreamFailure=false;

    publishedStream=true;publishedSession=true;
    assert(current()==Screen::connecting);
    publishedInputReady=true;++publishedStreamGeneration;
    publishedRumble={{0,65535,32768,1000},testNow,1,publishedStreamGeneration};draw(canvas);
    assert(testMotors.large_motor==255&&testMotors.small_motor==128);
    // The pad was opened once in vibration mode 3 (2 and 3 vibrate, 1 does not), logged at the
    // stream start, and the write is logged.
    assert(testVibrationMode==3&&testVibrationModeCalls==1);
    assert(std::find(testNotes.begin(),testNotes.end(),std::string("PAD vibration mode=3 rc=0x00000000 (mode 3 rc=0x00000000) set at pad open"))!=testNotes.end());
    assert(testNotes.back().find("PAD vibration large=255 small=128 rc=0x00000000 mode=3 rc=0x00000000 intensity=")==0);
    // A pad that refuses mode 3 is put in mode 2 (the other mode that vibrates) when it reopens.
    testVibrationModeRc=static_cast<int>(0x80920001u);pad=-1;draw(canvas);
    assert(pad>=0&&testVibrationMode==2&&testVibrationModeCalls==3&&padVibrationMode==2&&padVibrationFirstResult==testVibrationModeRc);
    testVibrationModeRc=0;
    testNow+=1000001;draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
    publishedRumble.receivedAt=testNow;++publishedRumble.revision;draw(canvas);assert(testMotors.large_motor);
    testConnected=false;draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
    testConnected=true;draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
    publishedRumble.receivedAt=testNow;++publishedRumble.revision;draw(canvas);assert(testMotors.large_motor);
    keyboard.show();draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor&&publishedPad.connected);
    keyboard.hide();draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
    publishedRumble.receivedAt=testNow;++publishedRumble.revision;draw(canvas);assert(testMotors.large_motor);
    ++publishedStreamGeneration;draw(canvas);assert(!testMotors.large_motor&&!testMotors.small_motor);
    publishedInputReady=false;
    for(unsigned button:{PS5_PAD_BUTTON_CROSS,PS5_PAD_BUTTON_CIRCLE,PS5_PAD_BUTTON_TRIANGLE,PS5_PAD_BUTTON_SQUARE,PS5_PAD_BUTTON_L1,PS5_PAD_BUTTON_R1,PS5_PAD_BUTTON_OPTIONS,PS5_PAD_BUTTON_UP}) {
        press(button);
        assert(command.load()==0&&!http.cancelled&&!searchInput.open&&!detailOpen&&section==Section::library);
    }
    {
        using opennow::InputEvent;
        InputEvent e;
        const auto drain=[&]{while(inputQueue.take(e,true)){}};
        const auto cancelled=[&]{return inputQueue.take(e,true)&&e.kind==InputEvent::Kind::cancel;};
        drain();
        publishedInputReady=false;
        testTouch.fingers=1;testTouch.touch[0]={300,300,4,{}};
        testButtons=PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
        testTouch.touch[0]={400,300,4,{}};draw(canvas);
        // No pointer before the input channel opens; the Select click is a gamepad button like the others.
        assert(!inputQueue.size()&&publishedPad.buttons==PS5_PAD_BUTTON_TOUCH_PAD);
        testTouch={};testButtons=0;draw(canvas);
        publishedInputReady=true;draw(canvas);
        {
            // Select mode, the default: a click is the gamepad Back button while held, never a mouse
            // button, and the finger still moves the pointer.
            assert(touchpadSelect);
            testTouch.fingers=1;testTouch.touch[0]={300,300,4,{}};
            testButtons=PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
            assert(publishedPad.buttons==PS5_PAD_BUTTON_TOUCH_PAD&&!inputQueue.size());
            testTouch.touch[0]={360,280,4,{}};draw(canvas);
            assert(publishedPad.buttons==PS5_PAD_BUTTON_TOUCH_PAD);
            assert(inputQueue.take(e,false)&&e.kind==InputEvent::Kind::move&&e.dx==60&&e.dy==-20&&!inputQueue.size());
            testButtons=0;draw(canvas);
            assert(publishedPad.buttons==0&&!inputQueue.size());
            testTouch={};draw(canvas);
            // Options + touchpad still ends the session, without a Back press.
            testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
            testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
            assert(take()==2&&http.cancelled&&publishedPad.buttons==PS5_PAD_BUTTON_OPTIONS&&!inputQueue.size());
            http.cancelled=false;
            testButtons=PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);assert(publishedPad.buttons==0);
            testButtons=0;draw(canvas);
            // A touchpad click pressed with Circle to close the keyboard is suppressed: no Back.
            testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
            testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
            testButtons=0;draw(canvas);assert(keyboard.open);
            testButtons=PS5_PAD_BUTTON_CIRCLE|PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
            assert(!keyboard.open&&publishedPad.buttons==0);
            draw(canvas);assert(publishedPad.buttons==0);
            testButtons=0;draw(canvas);drain();
            // Options + L3 switches to the mouse click for this stream and shows a notice; neither
            // button reaches the game. A second press switches back.
            testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
            testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_L3;draw(canvas);
            assert(!touchpadSelect&&touchpadNoticeUntil>testNow&&publishedPad.buttons==0&&!inputQueue.size()&&command.load()==0);
            testButtons=0;draw(canvas);assert(publishedPad.buttons==0);
            press(PS5_PAD_BUTTON_OPTIONS);
            testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_L3;draw(canvas);assert(touchpadSelect);
            testButtons=0;draw(canvas);
            press(PS5_PAD_BUTTON_OPTIONS);
            testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_L3;draw(canvas);assert(!touchpadSelect);
            testButtons=0;draw(canvas);
            testNow+=touchpadNoticeUs;draw(canvas);
            assert(publishedPad.buttons==0&&!inputQueue.size());
        }
        testButtons=PS5_PAD_BUTTON_CROSS|PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
        assert(publishedPad.connected&&publishedPad.buttons==PS5_PAD_BUTTON_CROSS);
        assert(inputQueue.take(e,false)&&e.kind==InputEvent::Kind::button&&e.button==1&&e.down&&!inputQueue.size());
        testButtons=PS5_PAD_BUTTON_CROSS;draw(canvas);
        assert(inputQueue.take(e,false)&&e.button==1&&!e.down&&!inputQueue.size());
        testTouch.fingers=2;testTouch.touch[0]={300,300,4,{}};testTouch.touch[1]={600,300,5,{}};
        testButtons=PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
        assert(inputQueue.take(e,false)&&e.button==3&&e.down&&publishedPad.buttons==0);
        testTouch.fingers=1;testButtons=0;draw(canvas);
        assert(inputQueue.take(e,false)&&e.button==3&&!e.down&&!inputQueue.size());
        testTouch.touch[0]={360,280,4,{}};draw(canvas);
        assert(inputQueue.take(e,false)&&e.kind==InputEvent::Kind::move&&e.dx==60&&e.dy==-20);
        testTouch={};
        {
            // Physical mouse buttons: each has its GeForce NOW number, back is 4 and forward is 5.
            using namespace opennow::physical;
            const struct {std::uint8_t mask,button;} map[]={{mouseLeft,1},{mouseMiddle,2},{mouseRight,3},{mouseBack,4},{mouseForward,5}};
            for(const auto& m:map) {
                physicalButtons.current=m.mask;draw(canvas);
                assert(inputQueue.take(e,false)&&e.kind==InputEvent::Kind::button&&e.button==m.button&&e.down&&!inputQueue.size());
                draw(canvas);assert(!inputQueue.size());
                physicalButtons.current=0;draw(canvas);
                assert(inputQueue.take(e,false)&&e.kind==InputEvent::Kind::button&&e.button==m.button&&!e.down&&!inputQueue.size());
            }
            // A reset (stream input stopped) releases held side buttons.
            physicalButtons.current=mouseBack|mouseForward;draw(canvas);
            assert(inputQueue.take(e,false)&&e.button==4&&e.down&&inputQueue.take(e,false)&&e.button==5&&e.down);
            physicalButtons.reset();draw(canvas);
            assert(inputQueue.take(e,false)&&e.button==4&&!e.down&&inputQueue.take(e,false)&&e.button==5&&!e.down);
            // Losing the pad cancels the queue, which releases them on the wire, and forgets them here.
            physicalButtons.current=mouseBack|mouseForward;draw(canvas);drain();
            testConnected=false;draw(canvas);
            assert(cancelled()&&!inputQueue.size()&&!sentMouse&&!physicalButtons.current);
            testConnected=true;draw(canvas);assert(!inputQueue.size());
        }
        testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
        assert(take()==2&&http.cancelled&&!inputQueue.size()&&publishedPad.buttons==PS5_PAD_BUTTON_OPTIONS);
        http.cancelled=false;

        press(PS5_PAD_BUTTON_SQUARE);assert(publishedPad.buttons==PS5_PAD_BUTTON_SQUARE);
        press(PS5_PAD_BUTTON_OPTIONS);assert(publishedPad.buttons==PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_SQUARE;draw(canvas);
        assert(publishedPad.buttons==PS5_PAD_BUTTON_TOUCH_PAD&&!inputQueue.size()&&command.load()==0&&!keyboard.open);
        draw(canvas);
        assert(publishedPad.buttons==PS5_PAD_BUTTON_TOUCH_PAD&&!inputQueue.size());
        testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
        assert(publishedPad.buttons==0);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_CROSS;draw(canvas);
        assert(publishedPad.buttons==PS5_PAD_BUTTON_CROSS);
        testButtons=0;draw(canvas);
        assert(publishedPad.buttons==0&&!inputQueue.size());
        press(PS5_PAD_BUTTON_OPTIONS);assert(publishedPad.buttons==PS5_PAD_BUTTON_OPTIONS);

        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
        assert(keyboard.open&&publishedPad.connected&&publishedPad.buttons==0&&cancelled()&&!inputQueue.size());
        assert(publishedPad.leftStick.x==128&&publishedPad.leftStick.y==128&&publishedPad.rightStick.x==128&&publishedPad.rightStick.y==128);
        press(PS5_PAD_BUTTON_CROSS);
        assert(inputQueue.take(e,true)&&e.kind==InputEvent::Kind::key&&e.key.vk==0x51&&!e.key.modifiers);
        press(PS5_PAD_BUTTON_SQUARE);
        assert(inputQueue.take(e,true)&&e.key.vk==0x08);
        press(PS5_PAD_BUTTON_TRIANGLE);
        assert(inputQueue.take(e,true)&&e.key.vk==0x20);
        press(PS5_PAD_BUTTON_L1);press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_CROSS);
        assert(inputQueue.take(e,true)&&e.key.vk==0x57&&e.key.modifiers==opennow::modifierShift);
        assert(command.load()==0&&publishedPad.connected);
        testTouch.fingers=1;testTouch.touch[0]={300,300,4,{}};
        press(PS5_PAD_BUTTON_TOUCH_PAD);
        testTouch.touch[0]={500,300,4,{}};testButtons=0;draw(canvas);
        assert(!inputQueue.size()&&publishedPad.connected&&keyboard.open);
        testTouch={};
        publishedInputReady=false;
        assert(draw(canvas)&&!draw(canvas));
        press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_SQUARE);press(PS5_PAD_BUTTON_TRIANGLE);
        assert(!inputQueue.size()&&keyboard.open);
        testButtons=0;draw(canvas);
        assert(!draw(canvas));
        publishedInputReady=true;
        assert(draw(canvas)&&!draw(canvas));
        press(PS5_PAD_BUTTON_CROSS);
        assert(inputQueue.size()==1);
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(!keyboard.open&&publishedPad.connected&&publishedPad.buttons==0&&cancelled()&&!inputQueue.size());
        testButtons=PS5_PAD_BUTTON_CIRCLE|PS5_PAD_BUTTON_CROSS;draw(canvas);
        assert(publishedPad.buttons==PS5_PAD_BUTTON_CROSS);
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(publishedPad.buttons==PS5_PAD_BUTTON_CIRCLE&&!keyboard.open);

        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
        assert(keyboard.open&&cancelled());
        testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
        press(PS5_PAD_BUTTON_CROSS);
        testButtons=PS5_PAD_BUTTON_OPTIONS;draw(canvas);
        assert(inputQueue.size()==1);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
        assert(!keyboard.open&&publishedPad.buttons==0&&cancelled()&&!inputQueue.size());
        testButtons=0;draw(canvas);

        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
        assert(keyboard.open&&cancelled());
        press(PS5_PAD_BUTTON_CROSS);
        assert(inputQueue.size()==1);
        testConnected=false;draw(canvas);
        assert(!keyboard.open&&!publishedPad.connected&&publishedPad.buttons==0&&cancelled()&&!inputQueue.size());
        testConnected=true;testButtons=0;draw(canvas);
        assert(!keyboard.open&&publishedPad.connected&&!inputQueue.size());

        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
        assert(keyboard.open&&cancelled());
        press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
        assert(take()==2&&http.cancelled&&!inputQueue.size());
        http.cancelled=false;
        testButtons=0;draw(canvas);
        assert(!draw(canvas));
        publishedStream=false;
        assert(draw(canvas)&&!keyboard.open&&cancelled());
        publishedStream=true;
        testButtons=PS5_PAD_BUTTON_TRIANGLE;draw(canvas);
        assert(!keyboard.open&&publishedPad.buttons==PS5_PAD_BUTTON_TRIANGLE);
        testButtons=0;draw(canvas);drain();
        const auto only=[&](InputEvent::Kind kind){unsigned n=0;InputEvent x;while(inputQueue.take(x,true)){assert(x.kind==kind||x.kind==InputEvent::Kind::move);if(x.kind==kind){e=x;++n;}}return n;};
        press(PS5_PAD_BUTTON_R3);assert(!launcher.active&&publishedPad.buttons==PS5_PAD_BUTTON_R3);
        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_R3;draw(canvas);
        assert(launcher.active&&!keyboard.open&&cancelled()&&publishedPad.connected&&publishedPad.buttons==0);
        assert(publishedPad.rightStick.x==128&&publishedPad.leftStick.y==128);
        testButtons=0;draw(canvas);assert(publishedPad.buttons==0);
        testRightStick={255,128};draw(canvas);
        {InputEvent x;assert(inputQueue.take(x,true)&&x.kind==InputEvent::Kind::move&&x.dx>=10&&x.dy==0);}
        assert(publishedPad.rightStick.x==128&&publishedPad.buttons==0);
        testRightStick={128,128};
        testButtons=PS5_PAD_BUTTON_R2;draw(canvas);
        assert(inputQueue.take(e,true)&&e.kind==InputEvent::Kind::button&&e.button==1&&e.down&&publishedPad.buttons==0);
        testTouch.fingers=1;testTouch.touch[0]={300,300,4,{}};
        testButtons=PS5_PAD_BUTTON_R2|PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
        assert(!inputQueue.size());
        testButtons=PS5_PAD_BUTTON_TOUCH_PAD;draw(canvas);
        assert(!inputQueue.size());
        testButtons=0;draw(canvas);
        assert(inputQueue.take(e,true)&&e.button==1&&!e.down&&!inputQueue.size());
        testTouch={};
        testTriggers={60,0};draw(canvas);
        assert(inputQueue.take(e,true)&&e.button==3&&e.down);
        testTriggers={};draw(canvas);
        assert(inputQueue.take(e,true)&&e.button==3&&!e.down);
        testButtons=PS5_PAD_BUTTON_UP;draw(canvas);
        assert(only(InputEvent::Kind::wheel)==1&&e.dy==120&&e.dx==0);
        for(unsigned i=0;i<8;++i)draw(canvas);
        assert(only(InputEvent::Kind::wheel)==0);
        draw(canvas);draw(canvas);
        assert(only(InputEvent::Kind::wheel)==1&&e.dy==120);
        testButtons=0;draw(canvas);
        assert(launcher.speed==1);press(PS5_PAD_BUTTON_SQUARE);assert(launcher.speed==2&&publishedPad.buttons==0&&!inputQueue.size());
        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_SQUARE;draw(canvas);
        assert(publishedPad.buttons==PS5_PAD_BUTTON_TOUCH_PAD&&launcher.active&&launcher.speed==2);
        testButtons=0;draw(canvas);assert(publishedPad.buttons==0);
        press(PS5_PAD_BUTTON_TRIANGLE);
        assert(keyboard.open&&launcher.active&&cancelled()&&publishedPad.connected);
        testRightStick={255,128};testButtons=PS5_PAD_BUTTON_R2;draw(canvas);
        assert(!inputQueue.size());
        testRightStick={128,128};testButtons=0;draw(canvas);
        press(PS5_PAD_BUTTON_CROSS);
        assert(inputQueue.take(e,true)&&e.kind==InputEvent::Kind::key);
        press(PS5_PAD_BUTTON_CIRCLE);
        assert(!keyboard.open&&launcher.active&&cancelled()&&publishedPad.connected&&publishedPad.buttons==0);
        testButtons=PS5_PAD_BUTTON_R2;draw(canvas);
        assert(inputQueue.take(e,true)&&e.button==1&&e.down);
        testButtons=PS5_PAD_BUTTON_R2|PS5_PAD_BUTTON_OPTIONS;draw(canvas);
        testButtons=PS5_PAD_BUTTON_R2|PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_R3;draw(canvas);
        assert(!launcher.active&&cancelled()&&!inputQueue.size()&&publishedPad.buttons==0);
        testButtons=PS5_PAD_BUTTON_R2;draw(canvas);
        assert(publishedPad.buttons==0&&!inputQueue.size());
        testButtons=0;draw(canvas);
        press(PS5_PAD_BUTTON_R2);assert(publishedPad.buttons==PS5_PAD_BUTTON_R2&&!inputQueue.size());
        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_R3;draw(canvas);
        assert(launcher.active&&cancelled());
        publishedInputReady=false;
        testButtons=PS5_PAD_BUTTON_R2;testRightStick={255,128};draw(canvas);
        assert(!inputQueue.size());
        publishedInputReady=true;testButtons=0;testRightStick={128,128};draw(canvas);drain();
        testConnected=false;draw(canvas);
        assert(!launcher.active&&cancelled());
        testConnected=true;testButtons=0;draw(canvas);
        press(PS5_PAD_BUTTON_OPTIONS);
        testButtons=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_R3;draw(canvas);
        assert(launcher.active&&cancelled());
        press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
        assert(take()==2&&http.cancelled&&!inputQueue.size());
        http.cancelled=false;
        publishedStream=false;testButtons=0;draw(canvas);
        assert(!launcher.active&&cancelled());
        publishedStream=true;draw(canvas);
    }
    press(PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_TOUCH_PAD);
    assert(take()==2&&http.cancelled);
    http.cancelled=false;publishedStream=false;publishedSession=false;
    testButtons=0;draw(canvas);
    assert(!testArt.paused());
    artCache=nullptr;

    // A saved-login outage offers sign-out, not application exit (issue #22).
    published.state=State::requesting;published.canSignOut=true;
    press(PS5_PAD_BUTTON_CROSS);assert(command.load()==0);
    press(PS5_PAD_BUTTON_CIRCLE);assert(take()==11&&http.cancelled);
    forwardLaunchMode.store(true);http.cancelled=false;
    press(PS5_PAD_BUTTON_CIRCLE);assert(take()==11&&http.cancelled);
    published.canSignOut=false;published.state=State::waiting;http.cancelled=false;
    press(PS5_PAD_BUTTON_CIRCLE);assert(take()==18&&http.cancelled);
    forwardLaunchMode.store(false);
    http.cancelled=false;published.canSignOut=false;
    // Network controls submit identifiers and preserve unrelated stream drafts.
    published.state=State::authenticated;section=Section::settings;
    settingsPane=SettingsPane::network;settingsContent=true;settingsRow=0;
    publishedNetwork.count=2;
    std::snprintf(publishedNetwork.names[0],opennow::regionNameSize,"EU-WEST");
    std::snprintf(publishedNetwork.names[1],opennow::regionNameSize,"EU-CENTRAL");
    const auto networkDraft=draft;
    Request firstRegion,secondRegion,lastRegion;
    press(PS5_PAD_BUTTON_RIGHT);
    assert(take(firstRegion)==20&&!std::strcmp(firstRegion.region,"EU-WEST"));
    // No publication between presses: the second press must advance again.
    press(PS5_PAD_BUTTON_RIGHT);
    assert(take(secondRegion)==20&&!std::strcmp(secondRegion.region,"EU-CENTRAL"));
    publishedNetwork.selectionRequest=firstRegion.regionRequest;publishedNetwork.saveError=EACCES;
    testButtons=0;draw(canvas);assert(regionPending);
    press(PS5_PAD_BUTTON_LEFT);
    assert(take(lastRegion)==20&&!std::strcmp(lastRegion.region,"EU-WEST"));
    publishedNetwork.selectionRequest=lastRegion.regionRequest;publishedNetwork.saveError=0;
    std::snprintf(publishedNetwork.preferred,sizeof(publishedNetwork.preferred),"EU-WEST");
    testButtons=0;draw(canvas);assert(!regionPending);
    press(PS5_PAD_BUTTON_LEFT);
    assert(take(lastRegion)==20&&!*lastRegion.region);
    // A failure of the latest request rolls back to the published preference.
    publishedNetwork.selectionRequest=lastRegion.regionRequest;publishedNetwork.saveError=EACCES;
    testButtons=0;draw(canvas);assert(!regionPending);
    press(PS5_PAD_BUTTON_RIGHT);
    assert(take(lastRegion)==20&&!std::strcmp(lastRegion.region,"EU-CENTRAL"));
    publishedNetwork.selectionRequest=lastRegion.regionRequest;publishedNetwork.saveError=0;
    std::snprintf(publishedNetwork.preferred,sizeof(publishedNetwork.preferred),"EU-CENTRAL");
    testButtons=0;draw(canvas);assert(!regionPending);
    // Superseding a queued selection cancels its optimistic display.
    press(PS5_PAD_BUTTON_LEFT);assert(regionPending);
    submit(16,{-1,-1,1,true,draft});
    testButtons=0;draw(canvas);assert(!regionPending&&take()==16);
    // A request already taken by the worker must still await its own result.
    press(PS5_PAD_BUTTON_LEFT);assert(take(lastRegion)==20&&regionPending);
    submit(16,{-1,-1,1,true,draft});
    testButtons=0;draw(canvas);assert(regionPending&&take()==16);
    publishedNetwork.selectionRequest=lastRegion.regionRequest;
    std::snprintf(publishedNetwork.preferred,sizeof(publishedNetwork.preferred),"%s",lastRegion.region);
    draw(canvas);assert(!regionPending);
    assert(draft==networkDraft);
    press(PS5_PAD_BUTTON_DOWN);press(PS5_PAD_BUTTON_CROSS);assert(take()==21);
    press(PS5_PAD_BUTTON_CIRCLE);assert(!settingsContent&&command.load()==0);
    publishedNetwork={};section=Section::library;

    published.state=State::failed;publishedSession=true;
    assert(current()==Screen::signIn);
    press(PS5_PAD_BUTTON_CIRCLE);assert(confirmClose&&command.load()==0);
    press(PS5_PAD_BUTTON_CROSS);
    assert(take()==10&&http.cancelled);
    http.cancelled=false;publishedSession=false;
    // Sign-in provider selector: default NVIDIA, cycle Left/Right, submit partner metadata, reload when alone.
    publishedProviders=opennow::defaultProviderView();
    publishedProviders.loaded=true;publishedProviders.count=2;
    std::snprintf(publishedProviders.items[1].idpId,opennow::providerIdSize,"z6t8yLbASocZyaERyRoWvr4cm3P2lN7qZgqNqmPpJOs");
    std::snprintf(publishedProviders.items[1].code,opennow::providerCodeSize,"GCS");
    std::snprintf(publishedProviders.items[1].name,opennow::providerNameSize,"GFN.AM");
    selectedProviderIndex=0;
    press(PS5_PAD_BUTTON_RIGHT);assert(selectedProviderIndex==1&&command.load()==0);
    Request signInReq;
    press(PS5_PAD_BUTTON_CROSS);
    assert(take(signInReq)==1&&!std::strcmp(signInReq.providerId,"z6t8yLbASocZyaERyRoWvr4cm3P2lN7qZgqNqmPpJOs")&&!std::strcmp(signInReq.providerName,"GFN.AM"));
    press(PS5_PAD_BUTTON_LEFT);assert(selectedProviderIndex==0&&command.load()==0);
    // Sign in never waits for partner discovery: it cancels a running one, and nothing else.
    assert(!http.cancelled);
    publishedProviders.loading=true;
    press(PS5_PAD_BUTTON_CROSS);assert(take()==1&&http.cancelled);
    publishedProviders.loading=false;http.cancelled=false;
    // A discovery that starts after the frame took its copy of the provider list is cancelled too.
    testButtons=0;draw(canvas);
    testMidFrame=[]{publishedProviders.loading=true;};
    testButtons=PS5_PAD_BUTTON_CROSS;draw(canvas);testMidFrame=nullptr;
    assert(take()==1&&http.cancelled);
    publishedProviders.loading=false;http.cancelled=false;
    // The login expired while partner A holds a seat: no switching, and Sign in asks for partner A.
    publishedSession=true;
    std::snprintf(publishedSessionProvider.idpId,opennow::providerIdSize,"partner_A");
    std::snprintf(publishedSessionProvider.name,opennow::providerNameSize,"Partner A");
    press(PS5_PAD_BUTTON_RIGHT);press(PS5_PAD_BUTTON_LEFT);press(PS5_PAD_BUTTON_LEFT);
    assert(selectedProviderIndex==0&&command.load()==0);
    press(PS5_PAD_BUTTON_CROSS);
    assert(take(signInReq)==1&&!std::strcmp(signInReq.providerId,"partner_A")&&!std::strcmp(signInReq.providerName,"Partner A"));
    // Once the session is gone the list is back.
    publishedSession=false;publishedSessionProvider={};
    press(PS5_PAD_BUTTON_RIGHT);assert(selectedProviderIndex==1);
    press(PS5_PAD_BUTTON_LEFT);assert(selectedProviderIndex==0&&command.load()==0);
    published.state=State::waiting;
    press(PS5_PAD_BUTTON_RIGHT);assert(selectedProviderIndex==0&&command.load()==0);
    published.state=State::idle;
    publishedProviders=opennow::defaultProviderView();selectedProviderIndex=0;
    std::snprintf(publishedProviders.error,sizeof(publishedProviders.error),"offline");
    press(PS5_PAD_BUTTON_SQUARE);assert(take()==22);
    publishedProviders=opennow::defaultProviderView();
    // Render Account pane with an Alliance Partner badge.
    published.state=State::authenticated;std::snprintf(published.providerName,sizeof(published.providerName),"GFN.AM");
    section=Section::settings;settingsPane=SettingsPane::account;settingsContent=true;testButtons=0;draw(canvas);
    published.providerName[0]=0;section=Section::library;settingsContent=false;
    published.state=State::failed;
    press(PS5_PAD_BUTTON_CROSS);
    assert(take()==1);
    published.state=State::waiting;
    press(PS5_PAD_BUTTON_CROSS);press(PS5_PAD_BUTTON_R1);
    assert(command.load()==0&&section==Section::library);
    published.state=State::authenticated;
    // Square closes and stops asking; the next Circle closes at once. Settings > About turns it back on.
    press(PS5_PAD_BUTTON_CIRCLE);assert(confirmClose);
    press(PS5_PAD_BUTTON_SQUARE);
    assert(take()==10&&http.cancelled&&!confirmClose&&!closeConfirmWanted);
    http.cancelled=false;
    press(PS5_PAD_BUTTON_CIRCLE);
    assert(take()==10&&http.cancelled&&!confirmClose);
    http.cancelled=false;
    section=Section::settings;settingsPane=SettingsPane::about;settingsContent=true;settingsRow=0;
    assert(opennow::ui::settingsRows(SettingsPane::about)==1);
    press(PS5_PAD_BUTTON_CROSS);assert(closeConfirmWanted);
    press(PS5_PAD_BUTTON_LEFT);assert(!closeConfirmWanted);
    press(PS5_PAD_BUTTON_RIGHT);assert(closeConfirmWanted);
    settingsContent=false;section=Section::library;
    http.cancelled=false;testButtons=0;draw(canvas);
    activeHttp=nullptr;
    std::puts("Native draw controller scenarios passed");
    return true;
}
}

int main() {ps5::demo::run(scenarios,"Native controller checks");}
