///////////////////////////////////////////////////////////////
// PhraseScript.h
// классы для связи диалогов со скриптами
///////////////////////////////////////////////////////////////

#include "InfoPortionDefs.h"

#pragma once

class CGameObject;
class CInventoryOwner;
class CUIXml;

class CDialogScriptHelper
{
public:
    void Load(CUIXml* ui_xml, XML_NODE phrase_node);

    bool Precondition(const CGameObject* pSpeaker, cpcstr dialog_id, cpcstr phrase_id) const;
    void Action(const CGameObject* pSpeaker, cpcstr dialog_id, cpcstr phrase_id) const;

    bool Precondition(const CGameObject* pSpeaker1, const CGameObject* pSpeaker2, cpcstr dialog_id, cpcstr phrase_id,
        cpcstr next_phrase_id) const;
    void Action(const CGameObject* pSpeaker1, const CGameObject* pSpeaker2, cpcstr dialog_id, cpcstr phrase_id) const;

    using PRECONDITION_VECTOR = xr_vector<shared_str>;
    const PRECONDITION_VECTOR& Preconditions() const { return m_Preconditions; }
    using ACTION_NAME_VECTOR = xr_vector<shared_str>;
    const ACTION_NAME_VECTOR& Actions() const { return m_ScriptActions; }
    void AddPrecondition(LPCSTR str);
    void AddAction(LPCSTR str);
    void AddHasInfo(LPCSTR str);
    void AddDontHasInfo(LPCSTR str);
    void AddGiveInfo(LPCSTR str);
    void AddDisableInfo(LPCSTR str);
    void SetScriptText(LPCSTR str) { m_sScriptTextFunc = str; }
    bool HasScriptText() const { return !m_sScriptTextFunc.empty(); }
    pcstr GetScriptText(const CGameObject* pSpeakerGO1, const CGameObject* pSpeakerGO2,
        cpcstr dialog_id, cpcstr phrase_id) const;

    // Legacy XML <script_text> contract.
    // Vanilla/Update: (speaker, dialog_id, phrase_id).
    // Monolith: (speaker1, speaker2, dialog_id, phrase_id, "") + parameters_table.
    pcstr GetLegacyScriptText(cpcstr func, const CGameObject* pSpeakerGO1, const CGameObject* pSpeakerGO2,
        cpcstr dialog_id, cpcstr phrase_id) const;

protected:
    //манипуляции с информацией во время вызовов Precondition и Action
    virtual bool CheckInfo(const CInventoryOwner* pOwner) const;
    virtual void TransferInfo(const CInventoryOwner* pOwner) const;

    //имя скриптовой функции, которая возвращает какой-то текст
    shared_str m_sScriptTextFunc;

    //скриптовые действия, которые активируется после того как
    //говорится фраза
    ACTION_NAME_VECTOR m_ScriptActions;

    using INFO_VECTOR = xr_vector<shared_str>;

    INFO_VECTOR m_GiveInfo;
    INFO_VECTOR m_DisableInfo;

    //список скриптовых предикатов, выполнение, которых необходимо
    //для того чтоб фраза стала доступной
    PRECONDITION_VECTOR m_Preconditions;

    //проверка наличия/отсутствия информации
    INFO_VECTOR m_HasInfo;
    INFO_VECTOR m_DontHasInfo;

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};
