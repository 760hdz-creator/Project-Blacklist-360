// Which host device plays which guest pad (split screen: the game reads pads 0 and 1 and has its own
// "PLAYER 2 PRESS A TO JOIN" lobby). A device takes a seat the first time it is used:
// - Shared keyboard (default): every keyboard and mouse is player 1's, with the first pad used. The second
//   pad used is player 2.
// - Split keyboards ([Input] SplitKeyboards=1): each keyboard is a player of its own, like a pad; the first
//   device used is player 1, the next player 2. A mouse goes to the keyboard player without a mouse who
//   pressed a key last.
// A device that leaves (pad unplugged) frees its seat. Not thread-safe: the caller locks.
#pragma once
#include <cstdint>

constexpr int kPlayers = 2;

enum class DeviceKind : uint8_t { Pad, Keyboard, Mouse };

class PlayerSeats
{
public:
    struct Seat
    {
        bool hasPad = false, hasKeyboard = false, hasMouse = false;
        uint64_t pad = 0, keyboard = 0, mouse = 0;
        double keyTime = 0; // last key press of its keyboard
        bool Empty() const { return !hasPad && !hasKeyboard; }
    };
    // The device's seat, -1 without one.
    int Find(DeviceKind kind, uint64_t id) const;
    // The device was used at time t (seconds): its seat, taking one when it has none and one fits; -1 when
    // none does. Keyboards and mice only take seats with split = true. open: how many seats can be taken (1:
    // only player 1's, while the title has not picked its profile: the pad that presses START there is the one
    // whose profile it uses, and that must be player 1).
    int Use(DeviceKind kind, uint64_t id, double t, bool split, int open = kPlayers);
    void Remove(DeviceKind kind, uint64_t id);
    void Reset() { *this = PlayerSeats{}; }
    void Swap(); // players 1 and 2 trade devices
    const Seat& operator[](int seat) const { return seats_[seat]; }
private:
    Seat seats_[kPlayers];
};
