#include "seatgesture.hpp"

#include "seatblend.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace HavokPack::SeatGesture
{
    namespace
    {
        using Quat = std::array<float, 4>; // x y z w

        Quat multiply(const Quat& a, const Quat& b)
        {
            return { a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2] };
        }

        Quat conjugate(const Quat& q)
        {
            return { -q[0], -q[1], -q[2], q[3] };
        }

        Quat normalised(Quat q)
        {
            float length = 0.f;
            for (float v : q)
                length += v * v;
            length = std::sqrt(length);
            if (!(length > 0.f))
                return { 0, 0, 0, 1 };
            for (float& v : q)
                v /= length;
            return q;
        }

        bool contains(std::string_view name, std::string_view token)
        {
            return name.find(token) != std::string_view::npos;
        }
    }

    bool isUpperBodyBone(std::string_view lowerName)
    {
        for (std::string_view reject : { "weapon", "shield", "magic", "camera", "target" })
            if (contains(lowerName, reject))
                return false;
        for (std::string_view accept :
            { "spine", "neck", "head", "clavicle", "upperarm", "forearm", "hand", "finger", "thumb" })
            if (contains(lowerName, accept))
                return true;
        return false;
    }

    bool allowsGesture(std::string_view seatClip)
    {
        if (!SeatBlend::isSeatIdle(seatClip))
            return false;
        return !contains(seatClip, "counter");
    }

    Transform overlay(const Transform& seat, const Transform& gestureNow, const Transform& gestureStart, float weight)
    {
        Transform out = seat;
        if (!(weight > 0.f) || !std::isfinite(weight))
            return out;
        const float w = std::min(weight, 1.f) * kStrength;
        const Quat change = multiply(conjugate(normalised(gestureStart.mRotation)), normalised(gestureNow.mRotation));
        Transform identity;
        Transform delta;
        delta.mRotation = change;
        const Transform scaled = SeatBlend::blend(identity, delta, w); // the short way round, w of the change
        out.mRotation = normalised(multiply(normalised(seat.mRotation), scaled.mRotation));
        return out;
    }
}
