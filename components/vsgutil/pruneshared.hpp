#ifndef VSGOPENMW_VSGUTIL_PRUNESHARED_H
#define VSGOPENMW_VSGUTIL_PRUNESHARED_H

#include <functional>
#include <vector>

#include <vsg/core/Object.h>
#include <vsg/core/ref_ptr.h>
#include <vsg/io/Logger.h>
#include <vsg/io/Options.h>
#include <vsg/utils/SharedObjects.h>

namespace vsgUtil
{
    /*
     * vsg::SharedObjects::prune() frees every cached object that only the cache still holds, on the spot. A scene that
     * dropped an object a moment ago may still be drawn by a frame in flight, so its images were destroyed while a
     * submitted command buffer used them (VUID-vkDestroyImage-image-01000, task 0406). pruneSharedObjects() first
     * hands those objects to the retirer (the engine's deletion queue, which keeps them for the frames in flight), so
     * that prune() finds them still referenced and leaves them in the cache; the next prune, after the queue let them
     * go, removes them. Objects that depended on a retired one follow a round later.
     *
     * Without a retirer (tests, tools with no frame loop) this is exactly prune().
     */
    using Retirer = std::function<void(vsg::ref_ptr<vsg::Object>)>;

    // Set by Render::Engine for as long as its deletion queue lives; any thread. An empty function clears it.
    void setSharedObjectsRetirer(Retirer retirer);

    // The objects prune() would free right now (held by the cache alone); the cache keeps its own references.
    std::vector<vsg::ref_ptr<vsg::Object>> pruneCandidates(vsg::SharedObjects& shared);

    void pruneSharedObjects(vsg::SharedObjects& shared);
}

#endif
