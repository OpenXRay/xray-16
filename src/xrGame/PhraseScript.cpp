#include "pch_script.h"
#include "PhraseScript.h"

#include "xrScriptEngine/script_engine.hpp"
#include "ai_space.h"
#include "GameObject.h"
#include "script_game_object.h"
#include "InfoPortion.h"
#include "InventoryOwner.h"
#include "ai_debug.h"
#include "xrUICore/XML/xrUIXmlParser.h"
#include "Actor.h"

#define XR_DIALOG_VANILLA  0
#define XR_DIALOG_MONOLITH 1 // парсер из monolith, не совместим с ванилой сделан чтобы не ломать #1373
#define XR_DIALOG_UPDATE   2 // OGSR-like lua runtime, совместим с ванилой

#ifndef XR_DIALOG_MODE
#define XR_DIALOG_MODE XR_DIALOG_UPDATE
#endif

template <typename TResult>
TResult EmptyResult()
{
    if constexpr (std::is_void_v<TResult>)
        return;
    else
        return TResult{};
}

template <typename TResult, typename... TArgs>
TResult InvokeFunctor(const luabind::functor<TResult>& lua_function, TArgs&&... args)
{
    if constexpr (std::is_void_v<TResult>)
    {
        lua_function(std::forward<TArgs>(args)...);
        return;
    }
    else
    {
        return lua_function(std::forward<TArgs>(args)...);
    }
}

static cpcstr StripPolarityPrefix(cpcstr expression, bool& is_positive)
{
    is_positive = true;
    if (expression[0] == '!')
    {
        is_positive = false;
        return expression + 1;
    }
    if (expression[0] == '=')
    {
        return expression + 1;
    }
    return expression;
}

template <typename TResult, typename... TArgs>
TResult InvokeDialogScript(cpcstr script_expression, TArgs&&... args)
{
    luabind::functor<TResult> lua_function;

#if XR_DIALOG_MODE == XR_DIALOG_MONOLITH
    string256 buffer = { 0 };
    xr_sprintf(buffer, sizeof(buffer), "%s", script_expression);
    auto parameters_table = luabind::newtable(GEnv.ScriptEngine->lua());

    cpcstr open_bracket = strchr(buffer, '(');
    cpcstr close_bracket = strchr(buffer, ')');
    if (open_bracket && close_bracket && open_bracket < close_bracket)
    {
        buffer[open_bracket - buffer] = '\0';
        buffer[close_bracket - buffer] = '\0';

        cpcstr parameters_str = open_bracket + 1;
        const int parameters_num = _GetItemCount(parameters_str, ':');
        for (int i = 0; i < parameters_num; ++i)
        {
            string64 parameter;
            _GetItem(parameters_str, i, parameter, sizeof(parameter), ':');
            parameters_table[i + 1] = parameter;
        }
    }

    if (!GEnv.ScriptEngine->functor(buffer, lua_function))
    {
        Msg("! Cannot find dialog script function [%s]", script_expression);
        return EmptyResult<TResult>();
    }
    return InvokeFunctor(lua_function, std::forward<TArgs>(args)..., parameters_table);

#elif XR_DIALOG_MODE == XR_DIALOG_UPDATE
    xr_string expression(script_expression);
    if (GEnv.ScriptEngine->functor(expression.c_str(), lua_function))
        return InvokeFunctor(lua_function, std::forward<TArgs>(args)...);

    luabind::functor<luabind::object> loadstring_functor;
    if (!GEnv.ScriptEngine->functor("loadstring", loadstring_functor))
    {
        Msg("! Cannot find loadstring");
        return EmptyResult<TResult>();
    }

    expression = "return " + expression;
    const luabind::object compiled_object = loadstring_functor(expression.c_str());

    auto compiled_function = luabind::object_cast<luabind::functor<TResult>>(compiled_object);
    if (!compiled_function)
    {
        Msg("! Cannot compile dialog script expression [%s]", script_expression);
        return EmptyResult<TResult>();
    }
    return InvokeFunctor(compiled_function, std::forward<TArgs>(args)...);

#else
    if (!GEnv.ScriptEngine->functor(script_expression, lua_function))
    {
        Msg("! Cannot find dialog script function [%s]", script_expression);
        return EmptyResult<TResult>();
    }
    return InvokeFunctor(lua_function, std::forward<TArgs>(args)...);
#endif
}

template <class T>
void LoadSequence(CUIXml* uiXml, XML_NODE phrase_node, cpcstr tag, T& str_vector)
{
    const size_t tag_num = uiXml->GetNodesNum(phrase_node, tag);
    str_vector.clear();
    str_vector.reserve(tag_num);
    for (size_t i = 0; i < tag_num; ++i)
    {
        cpcstr tag_text = uiXml->Read(phrase_node, tag, i, nullptr);
        str_vector.push_back(tag_text);
    }
}

void CDialogScriptHelper::Load(CUIXml* uiXml, XML_NODE phrase_node)
{
    LoadSequence(uiXml, phrase_node, "precondition", m_Preconditions);
    LoadSequence(uiXml, phrase_node, "action", m_ScriptActions);

    LoadSequence(uiXml, phrase_node, "has_info", m_HasInfo);
    LoadSequence(uiXml, phrase_node, "dont_has_info", m_DontHasInfo);

    LoadSequence(uiXml, phrase_node, "give_info", m_GiveInfo);
    LoadSequence(uiXml, phrase_node, "disable_info", m_DisableInfo);
}

bool CDialogScriptHelper::CheckInfo(const CInventoryOwner* pOwner) const
{
    VERIFY(pOwner);

    for (const auto& info_id : m_HasInfo)
    {
        if (!Actor()->HasInfo(info_id))
        {
#ifdef DEBUG
            if (psAI_Flags.test(aiDialogs))
                Msg("----rejected: [%s] has info %s", pOwner->Name(), info_id.c_str());
#endif
            return false;
        }
    }

    for (const auto& info_id : m_DontHasInfo)
    {
        if (Actor()->HasInfo(info_id))
        {
#ifdef DEBUG
            if (psAI_Flags.test(aiDialogs))
                Msg("----rejected: [%s] dont has info %s", pOwner->Name(), info_id.c_str());
#endif
            return false;
        }
    }
    return true;
}

void CDialogScriptHelper::TransferInfo(const CInventoryOwner* pOwner) const
{
    VERIFY(pOwner);

    for (const auto& info_id : m_GiveInfo)
        Actor()->TransferInfo(info_id, true);

    for (const auto& info_id : m_DisableInfo)
        Actor()->TransferInfo(info_id, false);
}

pcstr CDialogScriptHelper::GetScriptText(const CGameObject* pSpeakerGO1,
    const CGameObject* pSpeakerGO2, cpcstr dialog_id, cpcstr phrase_id) const
{
    if (m_sScriptTextFunc.empty() || !pSpeakerGO1 || !pSpeakerGO2)
        return "";

    pcstr result = InvokeDialogScript<pcstr>(m_sScriptTextFunc.c_str(),
        pSpeakerGO1->lua_game_object(), pSpeakerGO2->lua_game_object(),
        dialog_id, phrase_id, "");

    return result ? result : "";
}

pcstr CDialogScriptHelper::GetLegacyScriptText(cpcstr func, const CGameObject* pSpeakerGO1,
    const CGameObject* pSpeakerGO2, cpcstr dialog_id, cpcstr phrase_id) const
{
    if (!func || !*func)
        return "";

#if XR_DIALOG_MODE == XR_DIALOG_MONOLITH
    CScriptGameObject* pScriptSpeaker1 = pSpeakerGO1 ? pSpeakerGO1->lua_game_object() : nullptr;
    CScriptGameObject* pScriptSpeaker2 = pSpeakerGO2 ? pSpeakerGO2->lua_game_object() : nullptr;
    pcstr result = InvokeDialogScript<pcstr>(func, pScriptSpeaker1, pScriptSpeaker2, dialog_id, phrase_id, "");
#else
    const CGameObject* pSpeakerGO = smart_cast<const CActor*>(pSpeakerGO1) ? pSpeakerGO2 : pSpeakerGO1;
    CScriptGameObject* pScriptSpeaker = pSpeakerGO ? pSpeakerGO->lua_game_object() : nullptr;
    pcstr result = InvokeDialogScript<pcstr>(func, pScriptSpeaker, dialog_id, phrase_id);
#endif

    return result ? result : "";
}

bool CDialogScriptHelper::Precondition(const CGameObject* pSpeakerGO, cpcstr dialog_id, cpcstr phrase_id) const
{
    if (!CheckInfo(smart_cast<const CInventoryOwner*>(pSpeakerGO)))
    {
#ifdef DEBUG
        if (psAI_Flags.test(aiDialogs))
            Msg("dialog [%s] phrase[%s] rejected by CheckInfo", dialog_id, phrase_id);
#endif
        return false;
    }

    for (const auto& precondition : Preconditions())
    {
        if (precondition.empty())
        {
            Msg("! Missing precondition name for phrase[%s] dialog[%s]. Speaker[%s].",
                phrase_id, dialog_id, pSpeakerGO->cNameSect().c_str());
            continue;
        }

        bool is_positive = true;
        cpcstr expression = StripPolarityPrefix(precondition.c_str(), is_positive);

        bool result = InvokeDialogScript<bool>(expression, pSpeakerGO->lua_game_object());

        if (!is_positive)
            result = !result;

        if (!result)
        {
#ifdef DEBUG
            if (psAI_Flags.test(aiDialogs))
                Msg("dialog [%s] phrase[%s] rejected by script predicate", dialog_id, phrase_id);
#endif
            return false;
        }
    }
    return true;
}

void CDialogScriptHelper::Action(const CGameObject* pSpeakerGO, cpcstr dialog_id, cpcstr phrase_id) const
{
    for (const auto& action : Actions())
    {
        if (action.empty())
        {
            Msg("! Missing action name for phrase[%s] dialog[%s]. Speaker[%s].",
                phrase_id, dialog_id, pSpeakerGO->cNameSect().c_str());
            continue;
        }
        InvokeDialogScript<void>(action.c_str(), pSpeakerGO->lua_game_object(), dialog_id);
    }
    TransferInfo(smart_cast<const CInventoryOwner*>(pSpeakerGO));
}

bool CDialogScriptHelper::Precondition(const CGameObject* pSpeakerGO1, const CGameObject* pSpeakerGO2,
    cpcstr dialog_id, cpcstr phrase_id, cpcstr next_phrase_id) const
{
    if (!CheckInfo(smart_cast<const CInventoryOwner*>(pSpeakerGO1)))
    {
#ifdef DEBUG
        if (psAI_Flags.test(aiDialogs))
            Msg("dialog [%s] phrase[%s] rejected by CheckInfo", dialog_id, phrase_id);
#endif
        return false;
    }

    for (const auto& precondition : Preconditions())
    {
        if (precondition.empty())
        {
            Msg("! Missing precondition name for phrase[%s] dialog[%s]. First speaker[%s], second speaker[%s].",
                phrase_id, dialog_id, pSpeakerGO1->cNameSect().c_str(), pSpeakerGO2->cNameSect().c_str());
            continue;
        }

        bool is_positive = true;
        cpcstr expression = StripPolarityPrefix(precondition.c_str(), is_positive);

        bool result = InvokeDialogScript<bool>(expression,
            pSpeakerGO1->lua_game_object(), pSpeakerGO2->lua_game_object(),
            dialog_id, phrase_id, next_phrase_id);

        if (!is_positive)
            result = !result;

        if (!result)
        {
#ifdef DEBUG
            if (psAI_Flags.test(aiDialogs))
                Msg("dialog [%s] phrase[%s] rejected by script predicate", dialog_id, phrase_id);
#endif
            return false;
        }
    }
    return true;
}

void CDialogScriptHelper::Action(const CGameObject* pSpeakerGO1, const CGameObject* pSpeakerGO2,
    cpcstr dialog_id, cpcstr phrase_id) const
{
    TransferInfo(smart_cast<const CInventoryOwner*>(pSpeakerGO1));

    for (const auto& action : Actions())
    {
        if (action.empty())
        {
            Msg("! Missing action name for phrase[%s] dialog[%s]. First speaker[%s], second speaker[%s].",
                phrase_id, dialog_id, pSpeakerGO1->cNameSect().c_str(), pSpeakerGO2->cNameSect().c_str());
            continue;
        }
        InvokeDialogScript<void>(action.c_str(),
            pSpeakerGO1->lua_game_object(), pSpeakerGO2->lua_game_object(),
            dialog_id, phrase_id, "");
    }
}
