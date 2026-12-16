//
// Created by 22292 on 2024/11/1.
//

#include "Framework/Common/StringUtils.h"
#include <set>
#include "Inc/Objects/Type.h"
#include "Objects/Serialize.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/ALMath.hpp"
#include <algorithm>
#include <mutex>
#include <utility>

namespace Ailu
{
    using namespace Math;

    struct Type::RegistryState
    {
        Map<String, Type *> _global_types;
        HashMap<String, RegisterFunc> _global_register;
        bool _is_base_type_init = false;
    };

    Type::RegistryState &Type::GetRegistryState()
    {
        static RegistryState s_state;
        return s_state;
    }

    ClassTypeRegister::ClassTypeRegister(Type::RegisterFunc func, const String &name)
    {
        Type::GetRegistryState()._global_register[name] = func;
    }

    struct Enum::RegistryState
    {
        Map<String, Enum *> _global_enums;
        Queue<RegisterFunc> _registers;
        String _error_enum_value = "ErrorEnumValue";
    };

    Enum::RegistryState &Enum::GetRegistryState()
    {
        static RegistryState s_state;
        return s_state;
    }

    const String &Enum::GetErrorEnumValue()
    {
        return GetRegistryState()._error_enum_value;
    }

    EnumTypeRegister::EnumTypeRegister(Enum::RegisterFunc fn)
    {
        Enum::GetRegistryState()._registers.push(fn);
    }

    PropertyObserverHandle PropertyInfo::AddObserver(void *instance, Observer cb)
    {
        const u64 observer_id = _next_observer_id++;
        _observers.emplace_back(instance, observer_id, std::move(cb));
        return PropertyObserverHandle{this, instance, observer_id};
    }

    void PropertyInfo::RemoveObserver(void *instance, u64 observer_id)
    {
        std::erase_if(_observers, [instance, observer_id](const auto &entry)
        {
            return entry._instance == instance && entry._id == observer_id;
        });
    }

    const String &Enum::GetNameByIndex(u32 index) const
    {
        if (_enum_to_str_lut.contains(index))
        {
            return _enum_to_str_lut.at(index)->first;
        }
        return GetErrorEnumValue();
    }

    void Meta::Set(const String &key, String &value)
    {
        if (_values.contains(key) && std::holds_alternative<String>(_values[key]))
        {
            _values[key] = value;
            return;
        }
        _values[key] = value;
    }
    void Meta::Set(const String &key, i32 value)
    {
        if (_values.contains(key) && std::holds_alternative<i32>(_values[key]))
        {
            _values[key] = value;
            return;
        }
        _values[key] = value;
    }
    void Meta::Set(const String &key, f32 value)
    {
        if (_values.contains(key) && std::holds_alternative<f32>(_values[key]))
        {
            _values[key] = value;
            return;
        }
        _values[key] = value;
    }
    void Meta::Set(const String &key, bool value)
    {
        if (_values.contains(key) && std::holds_alternative<bool>(_values[key]))
        {
            _values[key] = value;
            return;
        }
        _values[key] = value;
    }
    String Meta::GetString(const String &key, const String &default_value) const
    {
        auto it = _values.find(key);
        return it != _values.end() && std::holds_alternative<String>(it->second) ? std::get<String>(it->second) : default_value;
    }
    int Meta::GetInt(const String &key, i32 default_value) const
    {
        auto it = _values.find(key);
        return it != _values.end() && std::holds_alternative<i32>(it->second) ? std::get<i32>(it->second) : default_value;
    }
    float Meta::GetFloat(const String &key, f32 default_value) const
    {
        auto it = _values.find(key);
        return it != _values.end() && std::holds_alternative<f32>(it->second) ? std::get<f32>(it->second) : default_value;
    }
    bool Meta::GetBool(const String &key, bool default_value) const
    {
        auto it = _values.find(key);
        return it != _values.end() && std::holds_alternative<bool>(it->second) ? std::get<bool>(it->second) : default_value;
    }

    PropertyInfo MemberBuilder::BuildProperty(MemberBuilder &b)
    {
        PropertyInfo p;
        p._member_type = EMemberType::kProperty;
        p._name = b._name;
        p._offset = b._offset;
        p._flags |= b._is_const ? EMemberFlags::kConst : 0u;
        p._flags |= b._is_static ? EMemberFlags::kStatic : 0u;
        p._flags |= b._is_public ? EMemberFlags::kPublic : 0u;
        p._flags |= b._is_pointer ? EMemberFlags::kPointer : 0u;
        p._flags |= b._is_ref ? EMemberFlags::kRef : 0u;
        const bool is_template = b._is_template || b._type_name.find('<') != String::npos;
        p._flags |= is_template ? EMemberFlags::kTemplate : 0u;
        p._meta = b._meta;
        p._serialize_fn = b._serialize_fn;
        p._deserialize_fn = b._deserialize_fn;
        p._type_name = b._type_name;
        p._template_info = TemplateParamInfo::Parse(b._type_name);
        return p;
    }

    FunctionInfo MemberBuilder::BuildFunction(MemberBuilder &b)
    {
        FunctionInfo f;
        f._member_type = EMemberType::kFunction;
        f._name = b._name;
        f._offset = b._offset;
        f._flags |= b._is_const ? EMemberFlags::kConst : 0u;
        f._flags |= b._is_static ? EMemberFlags::kStatic : 0u;
        f._flags |= b._is_public ? EMemberFlags::kPublic : 0u;
        f._meta = b._meta;
        f._ret_type_name = b._ret_type_name;
        f._ret_template_info = TemplateParamInfo::Parse(b._ret_type_name);
        f._mf_ptr = b._member_ptr;
        return f;
    }

    static bool IsEnumType(const String &type_name)
    {
        bool is_enum = su::BeginWith(type_name, "E");
        is_enum &= static_cast<bool>(isupper(type_name[1]));
        return is_enum;
    }

    // 递归解析模板
    TemplateParamInfo Ailu::TemplateParamInfo::ParseTemplate(const std::string &s, size_t &pos)
    {
        // 跳过空格
        static auto SkipSpaces = [](const std::string &s, size_t &pos)
        {
            while (pos < s.size() && std::isspace((unsigned char) s[pos])) ++pos;
        };

        // 读取一个标识符（允许 :: 和模板参数名）
        static auto ReadIdentifier = [](const std::string &s, size_t &pos) -> std::string
        {
            size_t start = pos;
            while (pos < s.size() && (std::isalnum((unsigned char) s[pos]) || s[pos] == '_' || s[pos] == ':'))
            {
                ++pos;
            }
            return s.substr(start, pos - start);
        };
        TemplateParamInfo info;
        SkipSpaces(s, pos);
        info._param_type_name = ReadIdentifier(s, pos);

        SkipSpaces(s, pos);
        if (pos < s.size() && s[pos] == '<')
        {
            // 进入模板参数
            ++pos;// 跳过 '<'
            while (pos < s.size())
            {
                SkipSpaces(s, pos);
                TemplateParamInfo child = ParseTemplate(s, pos);
                info._sub_params.push_back(std::move(child));

                SkipSpaces(s, pos);
                if (pos < s.size() && s[pos] == ',')
                {
                    ++pos;// 跳过逗号
                    continue;
                }
                else if (pos < s.size() && s[pos] == '>')
                {
                    ++pos;// 跳过 '>'
                    break;
                }
                else
                {
                    // 格式错误或结束
                    break;
                }
            }
        }
        return info;
    }

    TemplateParamInfo TemplateParamInfo::Parse(const String &full_type)
    {
        size_t pos = 0;
        return ParseTemplate(full_type, pos);
    }

    Ailu::PropertyObserverHandle::~PropertyObserverHandle()
    {
        if (_prop)
            _prop->RemoveObserver(_inst, _id);
    }

    PropertyObserverHandle::PropertyObserverHandle() : _prop(nullptr), _inst(nullptr), _id(0u) {}

    PropertyObserverHandle::PropertyObserverHandle(PropertyInfo *prop, void *instance, u64 id)
        : _prop(prop), _inst(instance), _id(id)
    {}

    PropertyObserverHandle::PropertyObserverHandle(PropertyObserverHandle &&other) noexcept
        : _prop(std::exchange(other._prop, nullptr)), _inst(std::exchange(other._inst, nullptr)), _id(std::exchange(other._id, 0u))
    {}

    void PropertyInfo::Notify(void *instance, EPropertyChangeSource source) const
    {
        if (!instance)
            return;
        for (auto& obs : _observers)
        {
            if (obs._instance && obs._instance == instance)
                obs._callback(instance);
        }
    }

    void PropertyInfo::NotifyObject(Object *obj, EPropertyChangeSource source) const
    {
        if (!obj)
            return;
        Notify(reinterpret_cast<void*>(obj), source);
        obj->OnPropertyChanged(*this);
    }

    void PropertyInfo::Serialize(void *instance, FArchive &ar) const
    {
        AL_ASSERT(_serialize_fn != nullptr);
        const String &name = _name;
        _serialize_fn(reinterpret_cast<u8 *>(instance) + _offset, ar, &name);
    }

    void PropertyInfo::Deserialize(void *instance, FArchive &ar) const
    {
        AL_ASSERT(_deserialize_fn != nullptr);
        if (auto *structured_archive = dynamic_cast<FStructedArchive *>(&ar);
            structured_archive != nullptr && structured_archive->IsLoading() &&
            !structured_archive->HasField(_name))
            return;
        const String &name = _name;
        _deserialize_fn(reinterpret_cast<u8 *>(instance) + _offset, ar, &name);
    }

    const Type *Ailu::PropertyInfo::GetType() const
    {
        if ((_flags & EMemberFlags::kTemplate) || _type_name.find('<') != String::npos)
            return nullptr;
        if (_type == nullptr)
            _type = Type::Find(_type_name);
        return _type;
    }

    const Type *Ailu::FunctionInfo::GetRetType()
    {
        if (_ret_type == nullptr)
            _ret_type = Type::Find(_ret_type_name);
        return _ret_type;
    }
    //------------------------------------------------------------------------------------------------------------
    void Type::RegisterType(Type *type)
    {
        auto &state = GetRegistryState();
        std::once_flag once;
        std::call_once(once, [&]()
                       {
            if (type->Name() == "Object")
                {
                    type->_base = nullptr;
                    type->_base_name = "";
                } });
        if (!state._is_base_type_init)
        {
            InitBaseTypeInfo();
            state._is_base_type_init = true;
        }
        if (!state._global_types.contains(type->FullName()))
        {
            for (auto &it: state._global_types)
            {
                auto &[full_name, cur_type] = it;
                if (cur_type->_base_name == type->FullName())
                {
                    cur_type->_base = type;
                    type->_derived_types.insert(cur_type);
                }
            }
            state._global_types[type->FullName()] = type;
            if (!type->_base_name.empty() && state._global_types.contains(type->_base_name))
            {
                Type *base_type = state._global_types[type->_base_name];
                if (base_type != type->_base)
                {
                    type->_base = base_type;
                    base_type->_derived_types.insert(type);
                }
            }
        }
    }

    const Type *Type::Find(const String &name)
    {
        auto &state = GetRegistryState();
        auto it = state._global_types.find(name);
        if (it == state._global_types.end())
        {
            LOG_DEBUG("Type::Find: Type not found: {},try register it...", name);
            if (auto itt = state._global_register.find(name); itt != state._global_register.end())
            {
                state._global_types[name] = const_cast<Type*>(state._global_register[name]());
                state._global_register.erase(name);
            }
            else
            {
                LOG_ERROR("Type::Find: Type not found: {}", name);
                return nullptr;
            }
        }
        return state._global_types[name];
    };

    Vector<const Type *> Type::GetAllTypes()
    {
        auto &state = GetRegistryState();
        while (!state._global_register.empty())
        {
            auto iter = state._global_register.begin();
            RegisterFunc register_func = std::move(iter->second);
            state._global_register.erase(iter);
            register_func();
        }

        Vector<const Type *> types;
        types.reserve(state._global_types.size());
        for (const auto &[name, type]: state._global_types)
            types.emplace_back(type);
        return types;
    }


    Type::Type()
    {
        _base = nullptr;
        _name = "Type";
        _full_name = "Ailu::Type";
        _namespace = "Ailu";
        _is_class = true;
        _is_abstract = false;
        _size = 0u;
        _base_name = "";
    }
    Type *Type::BaseType() const
    {
        return _base;
    }
    bool Type::IsClass() const
    {
        return _is_class;
    }
    bool Type::IsAbstract() const
    {
        return _is_abstract;
    }
    String Type::FullName() const
    {
        return _full_name;
    }
    String Type::Namespace() const
    {
        return _namespace;
    }
    const Vector<PropertyInfo> &Type::GetProperties() const
    {
        return _properties;
    }
    const Vector<FunctionInfo> &Type::GetFunctions() const
    {
        return _functions;
    }
    const Vector<MemberInfo *> &Type::GetMembers() const
    {
        return _members;
    }

    Type::Type(TypeInitializer initializer)
    {
        _name = initializer._name;
        _full_name = initializer._full_name;
        _namespace = initializer._namespace;
        _is_class = initializer._is_class;
        _is_abstract = initializer._is_abstract;
        _is_enum = false;
        _properties = initializer._properties;
        _functions = initializer._functions;
        _size = initializer._size;
        _base_name = initializer._base_name;
        _base = nullptr;
        _constructor = initializer._constructor;
        for (auto &prop: _properties)
            _members.emplace_back(&prop);
        for (auto &func: _functions)
            _members.emplace_back(&func);
        for (auto &member: _members)
            _members_lut[member->Name()] = member;
    }
    u32 Type::Size() const
    {
        return _size;
    }
    PropertyInfo *Type::FindPropertyByName(const String &name) const
    {
        if (_members_lut.contains(name))
            return dynamic_cast<PropertyInfo *>(_members_lut.at(name));
        return nullptr;
    }
    FunctionInfo *Type::FindFunctionByName(const String &name) const
    {
        if (_members_lut.contains(name))
            return dynamic_cast<FunctionInfo *>(_members_lut.at(name));
        return nullptr;
    }
    const std::set<Type *> &Type::DerivedTypes() const
    {
        return _derived_types;
    }

    //---------------------------------------------------------------------------------------Enum------------------------------------------------------------------------------
    Enum::Enum(const EnumInitializer &initializer) : Type(TypeInitializer{})
    {
        _name = initializer._name;
        _namespace = initializer._namespace;
        _full_name = initializer._full_name.empty() ? initializer._name : initializer._full_name;
        _is_class = false;
        _is_enum = true;
        _size = initializer._size;
        _str_to_enum_lut = initializer._str_to_enum_lut;
        for (auto &pair: _str_to_enum_lut)
        {
            _enum_to_str_lut[pair.second] = _str_to_enum_lut.find(pair.first);
            _enum_names.push_back(&pair.first);
        }
    }
    Enum *Enum::GetEnumByName(const String &name)
    {
        auto &state = GetRegistryState();
        if (state._global_enums.contains(name))
        {
            return state._global_enums[name];
        }
        return nullptr;
    }
    void Enum::InitTypeInfo()
    {
        auto &state = GetRegistryState();
        while (!state._registers.empty())
        {
            auto new_enum = state._registers.front()();
            state._registers.pop();
            LOG_DEBUG("Enum::InitTypeInfo: Register enum type: {}", new_enum->Name());
        }
    }
    void Enum::RegisterEnum(Enum *enum_ptr)
    {
        auto &state = GetRegistryState();
        state._global_enums[enum_ptr->Name()] = enum_ptr;
        state._global_enums[enum_ptr->FullName()] = enum_ptr;
        Type::RegisterType(enum_ptr);
    }

    i32 Enum::GetIndexByName(const std::string &name) const
    {
        if (_str_to_enum_lut.contains(name))
        {
            return (i32) _str_to_enum_lut.at(name);
        }
        return -1;
    }

    //---------------------------------------------

    //template<T>
    static void RegisterHelper(const String &name, u32 size)
    {
        TypeInitializer initializer;
        initializer._base_name = "";
        initializer._name = name;
        initializer._full_name = name;
        initializer._namespace = "";
        initializer._is_abstract = false;
        initializer._is_class = false;
        initializer._size = size;
        Type::RegisterType(AL_NEW_TAG(EMemoryTag::kCore, Type, initializer));
    }
    void Type::InitBaseTypeInfo()
    {
        auto &state = GetRegistryState();
        static auto make_base_type = [](const String &name, u32 size)->Type*
        {
            TypeInitializer initializer;
            initializer._base_name = "";
            initializer._name = name;
            initializer._full_name = name;
            initializer._namespace = "";
            initializer._is_abstract = false;
            initializer._is_class = false;
            initializer._size = size;
            return AL_NEW_TAG(EMemoryTag::kCore, Type, initializer);
        };
        Vector<Type *> all_base_types;
#define MAKE_BASE_TYPE(name) all_base_types.push_back(make_base_type(#name, sizeof(name)))
        MAKE_BASE_TYPE(i8);
        MAKE_BASE_TYPE(u8);
        MAKE_BASE_TYPE(i16);
        MAKE_BASE_TYPE(u16);
        MAKE_BASE_TYPE(i32);
        MAKE_BASE_TYPE(u32);
        MAKE_BASE_TYPE(i64);
        MAKE_BASE_TYPE(u64);
        MAKE_BASE_TYPE(f32);
        MAKE_BASE_TYPE(f64);
        MAKE_BASE_TYPE(bool);
        MAKE_BASE_TYPE(String);
        MAKE_BASE_TYPE(Vector2f);
        MAKE_BASE_TYPE(Vector3f);
        MAKE_BASE_TYPE(Vector4f);
        MAKE_BASE_TYPE(Vector2Int);
        MAKE_BASE_TYPE(Vector3Int);
        MAKE_BASE_TYPE(Vector4Int);
        MAKE_BASE_TYPE(Vector2UInt);
        MAKE_BASE_TYPE(Vector3UInt);
        MAKE_BASE_TYPE(Vector4UInt);
        MAKE_BASE_TYPE(Ailu::Math::Color);
        for (auto *type: all_base_types)
            state._global_types[type->FullName()] = type;
    }

    IMPL_STATIC_TYPE(i8)
    IMPL_STATIC_TYPE(u8)
    IMPL_STATIC_TYPE(i16)
    IMPL_STATIC_TYPE(u16)
    IMPL_STATIC_TYPE(i32)
    IMPL_STATIC_TYPE(u32)
    IMPL_STATIC_TYPE(i64)
    IMPL_STATIC_TYPE(u64)
    IMPL_STATIC_TYPE(f32)
    IMPL_STATIC_TYPE(f64)
    IMPL_STATIC_TYPE(bool)
    IMPL_STATIC_TYPE(String)
    IMPL_STATIC_TYPE(Vector2f)
    IMPL_STATIC_TYPE(Vector3f)
    IMPL_STATIC_TYPE(Vector4f)
    IMPL_STATIC_TYPE(Vector2Int)
    IMPL_STATIC_TYPE(Vector3Int)
    IMPL_STATIC_TYPE(Vector4Int)
    IMPL_STATIC_TYPE(Vector2UInt)
    IMPL_STATIC_TYPE(Vector3UInt)
    IMPL_STATIC_TYPE(Vector4UInt)
    IMPL_STATIC_TYPE(Ailu::Math::Color)
}// namespace Ailu
