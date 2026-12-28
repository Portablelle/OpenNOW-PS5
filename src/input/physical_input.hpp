// SPDX-License-Identifier: GPL-3.0-or-later
// A USB or Bluetooth keyboard and mouse connected to the PS5, forwarded to the
// cloud session next to the DualSense, as GeForce NOW on a PC does: the game
// sees both devices at once and switches between them itself.
//
// The PS5 system reports libSceKeyboard states and libSceMouse records. Their
// layouts are those used by prospero-win's native/pw_hid_ps5.c (the PS4/PS5
// reimplementations agree on them, and that title runs on hardware):
//
//   keyboard state, 96 bytes: u64 timestamp; 8 bytes; u8 connected (+3);
//     s32 key count; u32 locks; u32 modifiers (USB boot report bits);
//     u16 USB HID usages[16]; 32 reserved bytes
//   mouse record, 40 bytes: u64 timestamp; u8 connected (+3); u32 buttons;
//     s32 x, y (motion since the last record), wheel, tilt; u8 reserve[8]
//
// Keys travel as physical positions: the US virtual key and PC scan code of
// the key's place on the board. The cloud PC applies the keyboard layout
// negotiated when the session was created (keyboardLayout), so an AZERTY
// board types AZERTY characters when the session asked for fr-FR.
#pragma once
#include "input_queue.hpp"
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace opennow::physical {
constexpr std::size_t keyboardStateSize=96, mouseRecordSize=40, mouseRecords=64, keyboardKeys=16;
enum : std::uint8_t { mouseLeft=1, mouseRight=2, mouseMiddle=4, mouseBack=8, mouseForward=16 };
enum : std::uint8_t { metaModifier=8 };

struct KeyCode { std::uint16_t vk=0, scan=0; };

// USB HID usage (keyboard page) to the US virtual key and set-1 scan code of
// the same physical key. Extended scan codes carry 0x100, as the on-screen
// keyboard's arrows do. 0 when the key has no Windows equivalent.
constexpr KeyCode keyFor(std::uint8_t usage) noexcept {
    constexpr std::uint8_t letterScan[26]={0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
                                           0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c};
    if(usage>=0x04&&usage<=0x1d)return {static_cast<std::uint16_t>(0x41+usage-0x04),letterScan[usage-0x04]};
    if(usage>=0x1e&&usage<=0x26)return {static_cast<std::uint16_t>(0x31+usage-0x1e),static_cast<std::uint16_t>(0x02+usage-0x1e)};
    if(usage>=0x3a&&usage<=0x43)return {static_cast<std::uint16_t>(0x70+usage-0x3a),static_cast<std::uint16_t>(0x3b+usage-0x3a)};
    if(usage>=0x68&&usage<=0x73)return {static_cast<std::uint16_t>(0x7c+usage-0x68),static_cast<std::uint16_t>(0x64+usage-0x68)};
    switch(usage) {
    case 0x27: return {0x30,0x0b};
    case 0x28: return {0x0d,0x1c};   // Enter
    case 0x29: return {0x1b,0x01};   // Escape
    case 0x2a: return {0x08,0x0e};   // Backspace
    case 0x2b: return {0x09,0x0f};   // Tab
    case 0x2c: return {0x20,0x39};   // Space
    case 0x2d: return {0xbd,0x0c};   // - (AZERTY: ) °)
    case 0x2e: return {0xbb,0x0d};   // = (AZERTY: = +)
    case 0x2f: return {0xdb,0x1a};   // [ (AZERTY: ^ ¨)
    case 0x30: return {0xdd,0x1b};   // ] (AZERTY: $ £)
    case 0x31: return {0xdc,0x2b};   // backslash (ANSI)
    case 0x32: return {0xdc,0x2b};   // ISO key beside Enter (AZERTY: * µ)
    case 0x33: return {0xba,0x27};   // ; (AZERTY: M)
    case 0x34: return {0xde,0x28};   // ' (AZERTY: ù %)
    case 0x35: return {0xc0,0x29};   // ` (AZERTY: ²)
    case 0x36: return {0xbc,0x33};   // , (AZERTY: ; .)
    case 0x37: return {0xbe,0x34};   // . (AZERTY: : /)
    case 0x38: return {0xbf,0x35};   // / (AZERTY: ! §)
    case 0x39: return {0x14,0x3a};   // Caps Lock
    case 0x44: return {0x7a,0x57};   // F11
    case 0x45: return {0x7b,0x58};   // F12
    case 0x46: return {0x2c,0x137};  // Print Screen
    case 0x47: return {0x91,0x46};   // Scroll Lock
    case 0x48: return {0x13,0x45};   // Pause
    case 0x49: return {0x2d,0x152};  // Insert
    case 0x4a: return {0x24,0x147};  // Home
    case 0x4b: return {0x21,0x149};  // Page Up
    case 0x4c: return {0x2e,0x153};  // Delete
    case 0x4d: return {0x23,0x14f};  // End
    case 0x4e: return {0x22,0x151};  // Page Down
    case 0x4f: return {0x27,0x14d};  // Right
    case 0x50: return {0x25,0x14b};  // Left
    case 0x51: return {0x28,0x150};  // Down
    case 0x52: return {0x26,0x148};  // Up
    case 0x53: return {0x90,0x145};  // Num Lock
    case 0x54: return {0x6f,0x135};  // keypad /
    case 0x55: return {0x6a,0x37};   // keypad *
    case 0x56: return {0x6d,0x4a};   // keypad -
    case 0x57: return {0x6b,0x4e};   // keypad +
    case 0x58: return {0x0d,0x11c};  // keypad Enter
    case 0x59: return {0x61,0x4f};
    case 0x5a: return {0x62,0x50};
    case 0x5b: return {0x63,0x51};
    case 0x5c: return {0x64,0x4b};
    case 0x5d: return {0x65,0x4c};
    case 0x5e: return {0x66,0x4d};
    case 0x5f: return {0x67,0x47};
    case 0x60: return {0x68,0x48};
    case 0x61: return {0x69,0x49};
    case 0x62: return {0x60,0x52};   // keypad 0
    case 0x63: return {0x6e,0x53};   // keypad .
    case 0x64: return {0xe2,0x56};   // ISO key beside left Shift (AZERTY: < >)
    case 0x65: return {0x5d,0x15d};  // Menu
    default: return {};
    }
}

// The eight modifier keys, in the order of the USB boot report's bits:
// left Ctrl, Shift, Alt, GUI, then the right ones.
constexpr KeyCode modifierKeys[8]={{0xa2,0x1d},{0xa0,0x2a},{0xa4,0x38},{0x5b,0x15b},
                                   {0xa3,0x11d},{0xa1,0x36},{0xa5,0x138},{0x5c,0x15c}};

// The GeForce NOW keyboardLayout the session asks for, from the PS5 system
// language (SCE_SYSTEM_PARAM_LANG_*): the keyboard itself does not report its
// layout over USB. Only layouts the on-screen keyboard can also type are
// requested (StreamKeyboard::azertyKey); every other language keeps US QWERTY.
constexpr const char* layoutForLanguage(int language) noexcept {
    return language==2?"fr-FR":"en-US_qwerty";   // 2 is French (France); Canadian French boards are QWERTY
}
// Layouts whose right Alt is AltGr: keys typed with it carry Ctrl+Alt, as
// Windows reports AltGr.
inline bool altGrLayout(const char* layout) noexcept {
    return layout&&std::strncmp(layout,"en-US",5)!=0&&std::strcmp(layout,"ja-106")!=0&&
           std::strcmp(layout,"ko-KR")!=0&&std::strncmp(layout,"zh-",3)!=0;
}

struct KeyboardState { bool connected=false; std::uint8_t modifiers=0; std::bitset<256> keys; };
// Motion and wheel summed over a read; button states in timestamp order, so
// a click that starts and ends between two frames still reaches the game.
struct MouseFrame {
    int dx=0, dy=0, wheel=0;
    std::uint8_t buttons=0;
    bool seen=false;
    unsigned stateCount=0;
    std::uint8_t states[mouseRecords]{};
};

inline std::uint32_t read32(const std::uint8_t* p) noexcept {std::uint32_t v;std::memcpy(&v,p,4);return v;}
inline std::int32_t reads32(const std::uint8_t* p) noexcept {std::int32_t v;std::memcpy(&v,p,4);return v;}
inline std::uint64_t read64(const std::uint8_t* p) noexcept {std::uint64_t v;std::memcpy(&v,p,8);return v;}

inline KeyboardState parseKeyboard(const std::uint8_t* state) noexcept {
    KeyboardState out;
    if(!state[16])return out;
    out.connected=true;
    std::int32_t count=reads32(state+20);
    if(count<0)count=0;
    if(count>static_cast<std::int32_t>(keyboardKeys))count=keyboardKeys;
    out.modifiers=static_cast<std::uint8_t>(read32(state+28));
    for(std::int32_t i=0;i<count;++i) {
        std::uint16_t usage;std::memcpy(&usage,state+32+2*i,2);
        // 0..3 are "no key" and report errors (rollover); modifiers come from the bit mask.
        if(usage>=0x04&&usage<0xe0)out.keys.set(usage);
    }
    return out;
}

// Records are put in timestamp order (the system's order is not established).
// A disconnected record counts as no button held, so losing a mouse mid-drag
// releases its buttons.
inline MouseFrame parseMouse(const std::uint8_t* records,int count,std::uint64_t& newest) noexcept {
    MouseFrame out;
    if(count<0)count=0;
    if(count>static_cast<int>(mouseRecords))count=static_cast<int>(mouseRecords);
    unsigned order[mouseRecords];
    unsigned n=0;
    for(int i=0;i<count;++i) {
        const std::uint8_t* r=records+static_cast<std::size_t>(i)*mouseRecordSize;
        unsigned at=n++;
        while(at&&read64(records+static_cast<std::size_t>(order[at-1])*mouseRecordSize)>read64(r)){order[at]=order[at-1];--at;}
        order[at]=static_cast<unsigned>(i);
    }
    for(unsigned k=0;k<n;++k) {
        const std::uint8_t* r=records+static_cast<std::size_t>(order[k])*mouseRecordSize;
        const bool connected=r[8]!=0;
        if(connected){out.dx+=reads32(r+16);out.dy+=reads32(r+20);out.wheel+=reads32(r+24);}
        if(read64(r)<newest)continue;
        newest=read64(r);
        const auto buttons=connected?static_cast<std::uint8_t>(read32(r+12)&(mouseLeft|mouseRight|mouseMiddle|mouseBack|mouseForward)):std::uint8_t(0);
        if(!out.stateCount||out.states[out.stateCount-1]!=buttons)out.states[out.stateCount++]=buttons;
        out.buttons=buttons;out.seen=true;
    }
    return out;
}

// Button states waiting to reach the cloud PC, oldest first. A state is
// dropped only once every transition it needs was queued, so a full input
// queue delays a click instead of losing its press or release.
//
// The buffer is bounded. push() sends pending states before buffering a read
// and again whenever the buffer fills, so it overflows only when the input
// queue refuses `capacity` button changes that are still waiting. Then
// the newest waiting state merges with the incoming one: the oldest
// transitions and the final state are kept, the merged intermediate states
// are lost and counted in `merged` so the loss is reported (main logs it).
struct ButtonStates {
    static constexpr unsigned capacity=mouseRecords;
    std::uint8_t pending[capacity]{};
    unsigned count=0;
    unsigned merged=0;        // intermediate states lost to overflow
    std::uint8_t current=0;   // the last state fully sent

    void reset() noexcept {count=0;current=0;}
    void add(const MouseFrame& frame) noexcept {
        for(unsigned i=0;i<frame.stateCount;++i) {
            const auto state=frame.states[i];
            if(count&&pending[count-1]==state)continue;
            if(count==capacity) {
                // Replacing the newest state with one equal to the state before
                // it removes both (a press/release pair); otherwise one is lost.
                if(pending[count-2]==state){--count;merged+=2;}
                else{pending[count-1]=state;++merged;}
                continue;
            }
            pending[count++]=state;
        }
    }
    // send(state) queues the transitions to state and returns whether all were queued.
    template<class Send> void drain(Send&& send) noexcept {
        unsigned done=0;
        while(done<count&&send(pending[done])){current=pending[done];++done;}
        for(unsigned j=done;j<count;++j)pending[j-done]=pending[j];
        count-=done;
    }
    // Adds a read and sends what the queue takes. Pending states are sent
    // first and again whenever the buffer fills, so states are merged only
    // when the input queue refuses them, not because one read was large.
    template<class Send> void push(const MouseFrame& frame,Send&& send) noexcept {
        drain(send);
        MouseFrame one;one.stateCount=1;
        for(unsigned i=0;i<frame.stateCount;++i) {
            if(count==capacity)drain(send);
            one.states[0]=frame.states[i];
            add(one);
        }
        drain(send);
    }
};

// Turns keyboard states into key presses and releases on the input queue.
// Only events the queue accepted count as sent, so a full queue retries on
// the next poll instead of leaving a key held in the game.
struct KeyboardForwarder {
    std::bitset<256> sent;
    std::uint8_t sentModifiers=0;
    bool altGr=true;

    void reset() noexcept {sent.reset();sentModifiers=0;}
    // The GeForce NOW modifier flags for a key, without the key's own class.
    std::uint8_t flags(std::uint8_t mods,int ownClass) const noexcept {
        std::uint8_t f=0;
        if(ownClass!=1&&(mods&0x22))f|=modifierShift;
        if(ownClass!=0&&(mods&0x11))f|=modifierCtrl;
        if(ownClass!=2&&(mods&0x44))f|=modifierAlt;
        if(ownClass!=3&&(mods&0x88))f|=metaModifier;
        if(altGr&&ownClass<0&&(mods&0x40))f|=modifierCtrl|modifierAlt;
        return f;
    }
    // Returns how many events were queued.
    unsigned update(KeyboardState now,InputQueue& queue) noexcept {
        unsigned queued=0;
        // The ANSI backslash (0x31) and the ISO key beside Enter (0x32) are the
        // same Windows key: track them as one, so releasing one of two held
        // copies does not release the key the game still sees held.
        if(now.keys.test(0x32)){now.keys.reset(0x32);now.keys.set(0x31);}
        const std::uint8_t mods=now.connected?now.modifiers:0;
        // Releases first, so a quick tap of a different key never overlaps.
        for(unsigned u=4;u<256;++u)if(sent.test(u)&&!(now.connected&&now.keys.test(u))) {
            const auto k=keyFor(static_cast<std::uint8_t>(u));
            if(!queue.keyState({k.vk,k.scan,flags(mods,-1)},false))return queued;
            sent.reset(u);++queued;
        }
        for(unsigned b=0;b<8;++b) {
            const std::uint8_t bit=static_cast<std::uint8_t>(1U<<b);
            if((sentModifiers&bit)&&!(mods&bit)) {
                if(!queue.keyState({modifierKeys[b].vk,modifierKeys[b].scan,flags(mods,static_cast<int>(b%4))},false))return queued;
                sentModifiers&=static_cast<std::uint8_t>(~bit);++queued;
            }
        }
        for(unsigned b=0;b<8;++b) {
            const std::uint8_t bit=static_cast<std::uint8_t>(1U<<b);
            if(!(sentModifiers&bit)&&(mods&bit)) {
                if(!queue.keyState({modifierKeys[b].vk,modifierKeys[b].scan,flags(mods,static_cast<int>(b%4))},true))return queued;
                sentModifiers|=bit;++queued;
            }
        }
        if(!now.connected)return queued;
        for(unsigned u=4;u<256;++u)if(now.keys.test(u)&&!sent.test(u)) {
            const auto k=keyFor(static_cast<std::uint8_t>(u));
            if(!k.vk)continue;
            if(!queue.keyState({k.vk,k.scan,flags(mods,-1)},true))return queued;
            sent.set(u);++queued;
        }
        return queued;
    }
};
}
