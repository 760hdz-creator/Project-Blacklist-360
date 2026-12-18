// Device -> player seats (players.h).
#include <utility>
#include <players.h>

int PlayerSeats::Find(DeviceKind kind, uint64_t id) const
{
    for (int s = 0; s < kPlayers; s++)
    {
        const Seat& seat = seats_[s];
        if (kind == DeviceKind::Pad ? seat.hasPad && seat.pad == id
            : kind == DeviceKind::Keyboard ? seat.hasKeyboard && seat.keyboard == id
            : seat.hasMouse && seat.mouse == id)
            return s;
    }
    return -1;
}

int PlayerSeats::Use(DeviceKind kind, uint64_t id, double t, bool split, int open)
{
    int s = Find(kind, id);
    if (s >= 0)
    {
        if (kind == DeviceKind::Keyboard)
            seats_[s].keyTime = t;
        return s;
    }
    switch (kind)
    {
    case DeviceKind::Pad:
        // Shared keyboard: a seat needs no pad of its own yet. Split: the seat must be empty.
        for (s = 0; s < open; s++)
            if (split ? seats_[s].Empty() : !seats_[s].hasPad)
            {
                seats_[s].hasPad = true, seats_[s].pad = id;
                return s;
            }
        return -1;
    case DeviceKind::Keyboard:
        if (!split)
            return -1;
        for (s = 0; s < open; s++)
            if (seats_[s].Empty())
            {
                seats_[s].hasKeyboard = true, seats_[s].keyboard = id, seats_[s].keyTime = t;
                return s;
            }
        return -1;
    case DeviceKind::Mouse:
    {
        if (!split)
            return -1;
        int best = -1;
        for (s = 0; s < open; s++)
            if (seats_[s].hasKeyboard && !seats_[s].hasMouse && (best < 0 || seats_[s].keyTime > seats_[best].keyTime))
                best = s;
        if (best >= 0)
            seats_[best].hasMouse = true, seats_[best].mouse = id;
        return best;
    }
    }
    return -1;
}

void PlayerSeats::Remove(DeviceKind kind, uint64_t id)
{
    const int s = Find(kind, id);
    if (s < 0)
        return;
    if (kind == DeviceKind::Pad)
        seats_[s].hasPad = false;
    else if (kind == DeviceKind::Keyboard)
        seats_[s].hasKeyboard = seats_[s].hasMouse = false; // its mouse pairs again
    else
        seats_[s].hasMouse = false;
}

void PlayerSeats::Swap()
{
    std::swap(seats_[0], seats_[1]);
}
