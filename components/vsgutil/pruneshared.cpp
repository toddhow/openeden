#include "pruneshared.hpp"

#include <iterator>
#include <map>
#include <mutex>

namespace vsgUtil
{
    namespace
    {
        // Names the protected map of vsg::SharedObjects from a class derived from it (a member pointer taken through
        // the derived class is allowed to name it).
        struct Peek : vsg::SharedObjects
        {
            static auto& objects(vsg::SharedObjects& shared) { return shared.*(&Peek::_sharedObjects); }
        };

        // One queue entry for all the objects of one prune.
        struct Holder : vsg::Inherit<vsg::Object, Holder>
        {
            std::vector<vsg::ref_ptr<vsg::Object>> held;
        };

        struct Record
        {
            vsg::observer_ptr<vsg::Object> object; // a dead object means the address may be another one now
            vsg::observer_ptr<Holder> holder; // dead once the deletion queue has let the objects of that prune go
        };

        std::mutex sRetirerMutex;
        std::map<const vsg::Object*, Record> sRetired;
        Retirer sRetirer;
    }

    void setSharedObjectsRetirer(Retirer retirer)
    {
        const std::lock_guard lock(sRetirerMutex);
        sRetirer = std::move(retirer);
    }

    std::vector<vsg::ref_ptr<vsg::Object>> pruneCandidates(vsg::SharedObjects& shared)
    {
        std::vector<vsg::ref_ptr<vsg::Object>> result;
        std::scoped_lock lock(shared.mutex);
        const auto loadedId = std::type_index(typeid(vsg::LoadedObject));
        for (auto& [id, set] : Peek::objects(shared))
        {
            for (const auto& object : set)
            {
                if (id == loadedId)
                {
                    // prune() lets go of what a loaded object holds, which frees it when nothing else does.
                    auto& loaded = static_cast<vsg::LoadedObject&>(*object);
                    if (loaded.object && loaded.object->referenceCount() == 1)
                        result.push_back(loaded.object);
                }
                else if (object->referenceCount() == 1)
                    result.push_back(object);
            }
        }
        return result;
    }

    void pruneSharedObjects(vsg::SharedObjects& shared)
    {
        // Kept alive until prune() has run: it must see every retired candidate referenced.
        vsg::ref_ptr<Holder> holder;
        {
            const std::lock_guard lock(sRetirerMutex);
            if (sRetirer)
            {
                for (auto it = sRetired.begin(); it != sRetired.end();)
                    it = vsg::ref_ptr<vsg::Object>(it->second.object) ? std::next(it) : sRetired.erase(it);

                std::vector<vsg::ref_ptr<vsg::Object>> toRetire;
                for (auto& candidate : pruneCandidates(shared))
                {
                    const auto record = sRetired.find(candidate.get());
                    if (record != sRetired.end())
                    {
                        // Retired before: the queue has let it go (nothing holds the holder), so it is free to go.
                        const bool queueDone = !vsg::ref_ptr<Holder>(record->second.holder);
                        sRetired.erase(record);
                        if (queueDone)
                            continue;
                    }
                    toRetire.push_back(candidate);
                }
                if (!toRetire.empty())
                {
                    holder = Holder::create();
                    holder->held = std::move(toRetire);
                    for (auto& object : holder->held)
                        sRetired[object.get()]
                            = Record{ vsg::observer_ptr<vsg::Object>(object), vsg::observer_ptr<Holder>(holder) };
                    sRetirer(holder);
                }
            }
        }
        shared.prune();
    }
}
