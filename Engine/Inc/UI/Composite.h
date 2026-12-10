#ifndef UI_COMPOSITE_H
#define UI_COMPOSITE_H
#include "UIElement.h"
#include "Objects/Type.h"

namespace Ailu
{
    namespace UI
    {
        class AILU_API CompositeBuilder
        {
        public:
            struct Params
            {
                virtual ~Params() = default;
                std::function<void *()> _resolve_instance;
                std::function<void(PropertyInfo *)> _on_value_changing;
                std::function<void(PropertyInfo *)> _on_value_changed;
            };
            using Builder = std::function<Ref<UIElement>(const String &, PropertyInfo *, void *, Params *)>;

            static Ref<UIElement> BuildPropertyElement(const String &label, PropertyInfo *property, void *instance, Params *params = nullptr);
            static void RegisterBuilder(const Type *type, Builder builder);
            static void *ResolveInstance(void *fallback_instance, const Params *params)
            {
                if (params != nullptr && params->_resolve_instance)
                    return params->_resolve_instance();
                return fallback_instance;
            }

            template<typename TValue>
            static void RegisterBuilder(Builder builder)
            {
                RegisterBuilder(StaticClass<TValue>(), std::move(builder));
            }

            template<typename TValue>
            static void SetPropertyValue(PropertyInfo *property, void *instance, const TValue &value, Params *params)
            {
                void *target = ResolveInstance(instance, params);
                if (target == nullptr)
                    return;
                if (params != nullptr && params->_on_value_changing)
                    params->_on_value_changing(property);
                property->Set<TValue>(target, value, PropertyInfo::EPropertyChangeSource::kUI);
                if (params != nullptr && params->_on_value_changed)
                    params->_on_value_changed(property);
            }

        private:
            static void InitBuilders();

        private:
            inline static HashMap<const Type *, Builder> s_builders;
            inline static bool s_is_init = false;
        };
        
        struct FloatFieldParams : public CompositeBuilder::Params
        {
        public:
            Vector2f _range = {0.0f,-1.0f};
            f32 _step = 0.01f;
        };

        struct ObjectAssetFieldParams : public CompositeBuilder::Params
        {
        public:
            const Type *_object_type = nullptr;
            bool _allow_none = true;
        };

    }
}
#endif // UI_COMPOSITE_H
