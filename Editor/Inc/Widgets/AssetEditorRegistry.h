#pragma once
#ifndef __ASSETEDITORREGISTRY_H__
#define __ASSETEDITORREGISTRY_H__

#include "Dock/DockWindow.h"
#include "Editors/AssetEditor.h"
#include "Assets/AssetDatabase.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Common/ResourceMgr.h"

#include <functional>

namespace Ailu
{
    class Type;

    namespace Editor
    {
        class AssetEditorRegistry
        {
        public:
            using CreateEditorFunc = std::function<Ref<DockWindow>(const Guid &)>;
            using AssetOpenHandler = std::function<void(const Guid &)>;

            static AssetEditorRegistry &Get();
            void RegisterEditor(const Type *asset_type, CreateEditorFunc create_editor);

            template<typename TAsset, typename TEditor>
            void RegisterEditor()
            {
                RegisterEditor(TAsset::StaticType(), [](const Guid &guid) -> Ref<DockWindow>
                {
                    if (!ResourceMgr::Get().LoadSnapshot<TAsset>(guid))
                        return nullptr;
                    auto editor = MakeRef<TEditor>();
                    return editor->Open(guid) ? editor : nullptr;
                });
            }
            Ref<DockWindow> CreateEditor(const Guid &guid) const;
            bool HasEditor(const Type *asset_type) const;

            // 普通打开行为（不创建 DockWindow，例如 Scene / Prefab / Script / Mesh）。
            void RegisterOpenHandler(const Type *asset_type, AssetOpenHandler handler);
            bool HasOpenHandler(const Type *asset_type) const;
            bool CanOpen(const Type *asset_type) const;
            bool Open(const Guid &guid);

        private:
            AssetEditorRegistry();

        private:
            Map<const Type *, CreateEditorFunc> _editors;
            Map<const Type *, AssetOpenHandler> _open_handlers;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__ASSETEDITORREGISTRY_H__
