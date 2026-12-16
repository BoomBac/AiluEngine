#pragma once

#include "generated/AccessScopeFixture.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AccessDefaultStruct
    {
        GENERATED_BODY()
        APROPERTY()
        int _default_struct = 0;
    };

    ACLASS()
    class AccessExplicitClass
    {
        GENERATED_BODY()
        APROPERTY()
        int _default_class = 0;
    public:
        APROPERTY()
        int _explicit_public = 0;
    private:
        APROPERTY()
        int _explicit_private = 0;
    protected:
        APROPERTY()
        int _explicit_protected = 0;
    public:
        APROPERTY()
        int _public_tail = 0;
    };

    ACLASS()
    class AccessAfterPublicClass
    {
        GENERATED_BODY()
        APROPERTY()
        int _class_after_public = 0;
    private:
        APROPERTY()
        int _private_tail = 0;
    };

    ASTRUCT()
    struct AccessAfterPrivateStruct
    {
        GENERATED_BODY()
        APROPERTY()
        int _struct_after_private = 0;
    private:
        APROPERTY()
        int _struct_explicit_private = 0;
    protected:
        APROPERTY()
        int _struct_explicit_protected = 0;
    public:
        APROPERTY()
        int _struct_explicit_public = 0;
    };

    ACLASS()
    class AccessNestedClass
    {
        GENERATED_BODY()
    public:
        struct PrivateNested
        {
        private:
            int _unreflected = 0;
        };
        APROPERTY()
        int _public_after_private_nested = 0;
    private:
        struct PublicNested
        {
        public:
            int _unreflected = 0;
        };
        APROPERTY()
        int _private_after_public_nested = 0;

        class ForwardDeclared;
        APROPERTY()
        int _private_after_forward = 0;

        // public: { }
        /* public: { }
           protected: { } */
        const char *_literal = "public: { }";
        const char *_raw_literal = R"access(
            public: { }
        )access";
        APROPERTY()
        int _private_after_literals = 0;

        template<class T>
        struct TemplateNested
        {
        public:
            T _unreflected;
        };
        APROPERTY()
        int _private_after_template = 0;

        enum class NestedEnum
        {
            kFirst,
            kSecond
        };
        APROPERTY()
        int _private_after_enum = 0;
    public:
        AENUM()
        enum class ReflectedNestedEnum
        {
            kFirst,
            kSecond
        };
        APROPERTY()
        int _public_after_reflected_enum = 0;
    };
}
