#include "pch.h"
#include "Framework/Events/LayerStack.h"
#include "Framework/Common/Allocator.hpp"
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        void ValidateLayer(Layer *layer, const std::vector<Layer *> &layers)
        {
            if (layer == nullptr)
                throw std::invalid_argument("LayerStack::Push: layer is null");
            if (std::find(layers.begin(), layers.end(), layer) != layers.end())
                throw std::invalid_argument("LayerStack::Push: layer is already owned by this stack: " + layer->GetName());
#ifdef _DEBUG
            Vector<AllocatorAllocationSnapshot> allocations;
            Allocator::Get().CaptureActiveAllocations(allocations);
            const auto address = reinterpret_cast<u64>(layer);
            if (std::none_of(allocations.begin(), allocations.end(), [address](const auto &allocation) { return allocation._address == address; }))
                throw std::invalid_argument("LayerStack::Push: use AL_NEW(DerivedLayer), not ordinary new/stack storage; stack destroys with AL_DELETE: " +
                                            layer->GetName());
#endif
        }
    }
    LayerStack::LayerStack()
    {
        _layers_insert = _layers.begin();
    }
    LayerStack::~LayerStack()
    {
        for (auto layer: _layers)
        {
            layer->OnDetach();
            AL_DELETE(layer);
        }
    }
    void LayerStack::PushLayer(Layer* layer)
    {
        ValidateLayer(layer, _layers);
        _layers_insert = _layers.emplace(_layers.begin(), layer);
        if (_layers_insert == _layers.end())
            _layers_insert = _layers.begin();
        layer->OnAttach();
    }

    void LayerStack::PushOverLayer(Layer* overlayer)
    {
        ValidateLayer(overlayer, _layers);
        _layers.emplace_back(overlayer);
        overlayer->OnAttach();
    }
    void LayerStack::PopLayer(Layer* layer)
    {
        auto it = std::find(_layers.begin(), _layers.end(), layer);
        if (it != _layers.end())
        {
            layer->OnDetach();
            _layers.erase(it);
        }
    }
    void LayerStack::PopOverLayer(Layer* overlayer)
    {
        auto it = std::find(_layers.begin(), _layers.end(), overlayer);
        if (it != _layers.end())
        {
            overlayer->OnDetach();
            _layers.erase(it);
        }
    }
}
