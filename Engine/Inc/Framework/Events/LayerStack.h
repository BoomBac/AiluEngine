#pragma warning(push)
#pragma warning(disable: 4251) //std库直接暴露为接口dll在客户端上使用时可能会有问题，禁用该编译警告

#pragma once
#ifndef __LAYERSTACK_H__
#define __LAYERSTACK_H__
#include "Framework/Core/CoreMinimal.h"
#include "Layer.h"
namespace Ailu
{
	class AILU_API LayerStack
	{
	public:
		LayerStack();
		~LayerStack();

        // Takes ownership only on success. Allocate with AL_NEW(DerivedLayer); destruction uses AL_DELETE.
		void PushLayer(Layer* layer);
		void PushOverLayer(Layer* overlayer);
        // Detaches without deleting; caller resumes ownership and must AL_DELETE the layer.
		void PopLayer(Layer* layer);
		void PopOverLayer(Layer* overlayer);

		std::vector<Layer*>::iterator begin() { return _layers.begin(); }
		std::vector<Layer*>::iterator end() { return _layers.end(); }
	private:
		std::vector<Layer*> _layers;
		std::vector<Layer*>::iterator _layers_insert;
	};
}

#pragma warning(pop)
#endif // !LAYERSTACK_H__

