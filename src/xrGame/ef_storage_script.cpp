////////////////////////////////////////////////////////////////////////////
//	Module 		: ef_storage_script.cpp
//	Created 	: 25.03.2002
//  Modified 	: 11.10.2002
//	Author		: Dmitriy Iassenev
//	Description : Evaluation functions storage class
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "xrScriptEngine/script_engine.hpp"

#include "ef_storage.h"
#include "ai_space.h"
#include "script_game_object.h"
#include "script_game_object_impl.h"
#include "entity_alive.h"
#include "ef_base.h"
#include "xrServer_Objects_ALife.h"

CEF_Storage* ef_storage() { return (&ai().ef_storage()); }
float evaluate(CEF_Storage* ef_storage, LPCSTR function, CScriptGameObject* _0, CScriptGameObject* _1,
    CScriptGameObject* _2, CScriptGameObject* _3)
{
    CBaseFunction* f = ef_storage->function(function);
    if (!f)
    {
        GEnv.ScriptEngine->script_log(LuaMessageType::Error, "Cannot find evaluation function %s", function);
        return (0.f);
    }

    CNonALifeParams params;

    params.member() = smart_cast<CEntityAlive*>(_0 ? &_0->object() : 0);
    if (_0 && !params.member())
    {
        GEnv.ScriptEngine->script_log(
            LuaMessageType::Error, "object %s is not herited from CSE_ALifeSchedulable!", _0->cName().c_str());
        return (0.f);
    }

    params.enemy() = smart_cast<CEntityAlive*>(_1 ? &_1->object() : 0);
    if (_1 && !params.enemy())
    {
        GEnv.ScriptEngine->script_log(
            LuaMessageType::Error, "object %s is not herited from CSE_ALifeSchedulable!", _1->cName().c_str());
        return (0.f);
    }

    params.member_item() = _2 ? &_2->object() : nullptr;
    params.enemy_item() = _3 ? &_3->object() : nullptr;

    return (f->ffGetValue(params));
}

float evaluate(
    CEF_Storage* ef_storage, LPCSTR function, CScriptGameObject* _0, CScriptGameObject* _1, CScriptGameObject* _2)
{
    return (evaluate(ef_storage, function, _0, _1, _2, 0));
}

float evaluate(CEF_Storage* ef_storage, LPCSTR function, CScriptGameObject* _0, CScriptGameObject* _1)
{
    return (evaluate(ef_storage, function, _0, _1, 0, 0));
}

float evaluate(CEF_Storage* ef_storage, LPCSTR function, CScriptGameObject* _0)
{
    return (evaluate(ef_storage, function, _0, 0, 0, 0));
}

float evaluate(CEF_Storage* ef_storage, LPCSTR function, CSE_ALifeObject* _0, CSE_ALifeObject* _1, CSE_ALifeObject* _2,
    CSE_ALifeObject* _3)
{
    CBaseFunction* f = ef_storage->function(function);
    if (!f)
    {
        GEnv.ScriptEngine->script_log(LuaMessageType::Error, "Cannot find evaluation function %s", function);
        return (0.f);
    }

    CALifeParams params;
    params.member() = smart_cast<CSE_ALifeSchedulable*>(_0);
    if (_0 && !params.member())
    {
        GEnv.ScriptEngine->script_log(
            LuaMessageType::Error, "object %s is not herited from CSE_ALifeSchedulable!", _0->name_replace());
        return (0.f);
    }

    params.enemy() = smart_cast<CSE_ALifeSchedulable*>(_1);
    if (_1 && !params.enemy())
    {
        GEnv.ScriptEngine->script_log(
            LuaMessageType::Error, "object %s is not herited from CSE_ALifeSchedulable!", _1->name_replace());
        return (0.f);
    }

    params.member_item() = _2;
    params.enemy_item() = _3;

    return (f->ffGetValue(params));
}


float evaluate(CEF_Storage* ef_storage, LPCSTR function, CSE_ALifeObject* _0, CSE_ALifeObject* _1, CSE_ALifeObject* _2)
{
    return (evaluate(ef_storage, function, _0, _1, _2, 0));
}

float evaluate(CEF_Storage* ef_storage, LPCSTR function, CSE_ALifeObject* _0, CSE_ALifeObject* _1)
{
    return (evaluate(ef_storage, function, _0, _1, 0, 0));
}

float evaluate(CEF_Storage* ef_storage, LPCSTR function, CSE_ALifeObject* _0)
{
    return (evaluate(ef_storage, function, _0, 0, 0, 0));
}

void CEF_Storage::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        def("ef_storage", &ef_storage),

        class_<CEF_Storage>("cef_storage")
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CScriptGameObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CScriptGameObject*, CScriptGameObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CScriptGameObject*, CScriptGameObject*, CScriptGameObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CScriptGameObject*, CScriptGameObject*, CScriptGameObject*, CScriptGameObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CSE_ALifeObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CSE_ALifeObject*, CSE_ALifeObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CSE_ALifeObject*, CSE_ALifeObject*, CSE_ALifeObject*))(&evaluate))
            .def("evaluate", (float (*)(CEF_Storage*, LPCSTR, CSE_ALifeObject*, CSE_ALifeObject*, CSE_ALifeObject*, CSE_ALifeObject*))(&evaluate))
    ];
}
