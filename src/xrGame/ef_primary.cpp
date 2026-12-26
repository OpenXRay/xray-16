////////////////////////////////////////////////////////////////////////////
//	Module 		: ef_primary.cpp
//	Created 	: 13.06.2003
//  Modified 	: 13.06.2003
//	Author		: Dmitriy Iassenev
//	Description : Primary evaluation function classes
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "Weapon.h"
#include "entity_alive.h"
#include "InventoryOwner.h"
#include "alife_simulator.h"
#include "ef_storage.h"
#include "ai_space.h"
#include "xrAICore/Navigation/game_graph.h"
#include "Inventory.h"
#include "xrServer_Objects_ALife_Monsters.h"
#include "ef_primary.h"
#include "alife_human_brain.h"
#include "alife_human_object_handler.h"

//#define NO_HUMAN_BRAIN

CLASS_ID CBaseFunction::clsid_member_item(const CNonALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    return (params.member_item()->CLS_ID);
}

CLASS_ID CBaseFunction::clsid_member_item(const CALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    return (params.member_item()->m_tClassID);
}

CLASS_ID CBaseFunction::clsid_enemy_item(const CNonALifeParams& params) const
{
    VERIFY2(params.enemy_item(), "No object specified for evaluation function");
    return (params.enemy_item()->CLS_ID);
}

CLASS_ID CBaseFunction::clsid_enemy_item(const CALifeParams& params) const
{
    VERIFY2(params.enemy_item(), "No object specified for evaluation function");
    return (params.enemy_item()->m_tClassID);
}

CLASS_ID CBaseFunction::clsid_member(const CNonALifeParams& params) const
{
    VERIFY2(params.member(), "No object specified for evaluation function");
    return (params.member()->CLS_ID);
}

CLASS_ID CBaseFunction::clsid_member(const CALifeParams& params) const
{
    VERIFY2(params.member(), "No object specified for evaluation function");
    const CSE_ALifeDynamicObject* l_tpALifeDynamicObject =
        smart_cast<const CSE_ALifeDynamicObject*>(params.member());
    VERIFY2(l_tpALifeDynamicObject, "Invalid object passed to the evaluation function");
    return (l_tpALifeDynamicObject->m_tClassID);
}

CLASS_ID CBaseFunction::clsid_enemy(const CNonALifeParams& params) const
{
    VERIFY2(params.enemy(), "No object specified for evaluation function");
    return (params.enemy()->CLS_ID);
}

CLASS_ID CBaseFunction::clsid_enemy(const CALifeParams& params) const
{
    VERIFY2(params.enemy(), "No object specified for evaluation function");
    const CSE_ALifeDynamicObject* l_tpALifeDynamicObject =
        smart_cast<const CSE_ALifeDynamicObject*>(params.enemy());
    VERIFY2(l_tpALifeDynamicObject, "Invalid object passed to the evaluation function");
    return (l_tpALifeDynamicObject->m_tClassID);
}

float CDistanceFunction::ffGetValue(const CNonALifeParams& params) const
{
    return params.member()->Position().distance_to(params.enemy()->Position());
}

float CDistanceFunction::ffGetValue(const CALifeParams& params) const
{
    return params.member()->base()->Position().distance_to(params.enemy()->base()->Position());
}

float CPersonalHealthFunction::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.member(), "No object specified for evaluation function");
    return (params.member()->GetfHealth());
}

float CPersonalHealthFunction::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    return (l_tpALifeMonsterAbstract->get_health());
}

u32 CPersonalHealthFunction::dwfGetDiscreteValue(
    const CNonALifeParams& params, u32 dwDiscretizationValue) const
{
    float fTemp = ffGetValue(params);
    float maxHealth = params.member()->GetMaxHealth();
    if (fTemp <= m_fMinResultValue)
        return (0);
    else if (fTemp >= maxHealth)
        return (dwDiscretizationValue - 1);
    else
        return (iFloor((fTemp - m_fMinResultValue) / (maxHealth - m_fMinResultValue) *
                float(dwDiscretizationValue - 1) +
            .5f));
}

u32 CPersonalHealthFunction::dwfGetDiscreteValue(
    const CALifeParams& params, u32 dwDiscretizationValue) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    float fTemp = l_tpALifeMonsterAbstract->get_health();
    float maxHealth = l_tpALifeMonsterAbstract->g_MaxHealth();
    if (fTemp <= m_fMinResultValue)
        return (0);
    else if (fTemp >= maxHealth)
        return (dwDiscretizationValue - 1);
    else
        return (iFloor((fTemp - m_fMinResultValue) / (maxHealth - m_fMinResultValue) *
                float(dwDiscretizationValue - 1) +
            .5f));
}

float CPersonalMoraleFunction::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY(params.member());
    return (params.member()->m_fMorale);
}

float CPersonalMoraleFunction::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    return (l_tpALifeMonsterAbstract->m_fMorale);
}

float CPersonalCreatureTypeFunction::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.member(), "No object specified for evaluation function");
    u32 result = params.member()->ef_creature_type();
    VERIFY(float(result) < m_fMaxResultValue + 1);
    return (float(result));
}

float CPersonalCreatureTypeFunction::ffGetValue(const CALifeParams& params) const
{
    VERIFY2(params.member(), "No object specified for evaluation function");
    u32 result = params.member()->ef_creature_type();
    VERIFY(float(result) < m_fMaxResultValue + 1);
    return (float(result));
}

u32 CPersonalWeaponTypeFunction::dwfGetWeaponType(const CNonALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    return (params.member_item()->ef_weapon_type());
}

u32 CPersonalWeaponTypeFunction::dwfGetWeaponType(const CALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    return (params.member_item()->ef_weapon_type());
}

float CPersonalWeaponTypeFunction::ffGetTheBestWeapon(const CNonALifeParams& params) const
{
    u32 dwBestWeapon = 0;

    if (params.member() && params.member_item())
        return (float(dwfGetWeaponType(params)));

    if (params.member())
    {
        const CInventoryOwner* tpInventoryOwner = smart_cast<const CInventoryOwner*>(params.member());
        if (tpInventoryOwner)
        {
            u16 I = tpInventoryOwner->inventory().FirstSlot();
            u16 E = tpInventoryOwner->inventory().LastSlot();
            for (; I <= E; ++I)
            {
                PIItem iitem = tpInventoryOwner->inventory().ItemFromSlot(I);
                if (iitem)
                {
                    CWeapon* tpCustomWeapon = smart_cast<CWeapon*>(iitem);
                    if (tpCustomWeapon &&
                        (tpCustomWeapon->GetSuitableAmmoTotal(true) > tpCustomWeapon->GetAmmoMagSize() / 10))
                    {
                        CNonALifeParams localParams = params;
                        localParams.member_item() = tpCustomWeapon;
                        u32 dwCurrentBestWeapon = dwfGetWeaponType(localParams);
                        if (dwCurrentBestWeapon > dwBestWeapon)
                            dwBestWeapon = dwCurrentBestWeapon;
                    }
                }
            }
        }
    }
    return (float(dwBestWeapon));
}

float CPersonalWeaponTypeFunction::ffGetTheBestWeapon(const CALifeParams& params) const
{
    u32 dwBestWeapon = 0;

    if (!params.member() || !params.member()->m_tpCurrentBestWeapon)
        return (0);

    CALifeParams localParams = params;
    localParams.member_item() = params.member()->m_tpCurrentBestWeapon;
    dwBestWeapon = dwfGetWeaponType(localParams);
    return (float(dwBestWeapon));
}

float CPersonalWeaponTypeFunction::ffGetValue(const CNonALifeParams& params) const
{
    float result;
    if (params.member()->natural_weapon())
        result = (float)params.member()->ef_weapon_type();
    else
        result = ffGetTheBestWeapon(params);
    VERIFY(result < m_fMaxResultValue + 1.f);
    return (result);
}

float CPersonalWeaponTypeFunction::ffGetValue(const CALifeParams& params) const
{
    float result;
    VERIFY2(params.member(), "No object specified for evaluation function");
    if (params.member()->natural_weapon())
        result = (float)params.member()->ef_weapon_type();
    else
        result = ffGetTheBestWeapon(params);
    VERIFY(result < m_fMaxResultValue + 1.f);
    return (result);
}

float CPersonalAccuracyFunction::ffGetValue(const CNonALifeParams& params) const
{
    return (params.member()->m_fAccuracy);
}

float CPersonalAccuracyFunction::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    return (l_tpALifeMonsterAbstract->m_fAccuracy);
}

float CPersonalIntelligenceFunction::ffGetValue(const CNonALifeParams& params) const
{
    return (params.member()->m_fIntelligence);
}

float CPersonalIntelligenceFunction::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    return (l_tpALifeMonsterAbstract->m_fIntelligence);
}

float CPersonalRelationFunction::ffGetValue(const CNonALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement relation function")
    return (0);
}

float CPersonalRelationFunction::ffGetValue(const CALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement relation function")
    return (0);
}

float CPersonalGreedFunction::ffGetValue(const CNonALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement greed function")
    return (0);
}

float CPersonalGreedFunction::ffGetValue(const CALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement greed function")
    return (0);
}

float CPersonalAggressivenessFunction::ffGetValue(const CNonALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement aggressiveness function")
    return (0);
}

float CPersonalAggressivenessFunction::ffGetValue(const CALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement aggressiveness function")
    return (0);
}

float CEnemyMoraleFunction::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY(params.enemy());
    return (params.enemy()->m_fMorale);
}

float CEnemyMoraleFunction::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.enemy());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    return (l_tpALifeMonsterAbstract->m_fMorale);
}

float CEnemyEquipmentCostFunction::ffGetValue(const CNonALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement enemy equipment cost function")
    return (0);
}

float CEnemyEquipmentCostFunction::ffGetValue(const CALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement enemy equipment cost function")
    return (0);
}

float CEnemyRukzakWeightFunction::ffGetValue(const CNonALifeParams& params) const
{
    float m_fLastValue;
    if (params.member())
    {
        const CInventoryOwner* tpInventoryOwner = smart_cast<const CInventoryOwner*>(params.member());
        if (tpInventoryOwner)
            m_fLastValue = tpInventoryOwner->inventory().TotalWeight();
        else
            m_fLastValue = 0;
    }
    else
    {
        m_fLastValue = 0;
    }
    return (m_fLastValue);
}

float CEnemyRukzakWeightFunction::ffGetValue(const CALifeParams& params) const
{
    //		CSE_ALifeHumanAbstract *l_tpALifeHumanAbstract =
    // smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    //		if (l_tpALifeHumanAbstract)
    //			m_fLastValue	= l_tpALifeHumanAbstract->m_fCumulativeItemMass;
    //		else
    return (0);
}

float CEnemyAnomalityFunction::ffGetValue(const CNonALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement enemy anomality function")
    return (0);
}

float CEnemyAnomalityFunction::ffGetValue(const CALifeParams& params) const
{
#pragma todo("Dima to Dima : Implement enemy anomality function")
    return (0);
}

float CGraphPointType0::ffGetValue(const CNonALifeParams& params) const
{
    return (0);
}

float CGraphPointType0::ffGetValue(const CALifeParams& params) const
{
    return (ai().game_graph().vertex(params.member_item()->m_tGraphID)->vertex_type()[0]);
}

float CPersonalEyeRange::ffGetValue(const CNonALifeParams& params) const
{
    return (0);
}

float CPersonalEyeRange::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    return (l_tpALifeMonsterAbstract->m_fEyeRange);
}

float CPersonalMaxHealth::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.member(), "No object specified for evaluation function");
    return (params.member()->GetMaxHealth());
}

float CPersonalMaxHealth::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeMonsterAbstract* l_tpALifeMonsterAbstract =
        smart_cast<const CSE_ALifeMonsterAbstract*>(params.member());
    VERIFY3(l_tpALifeMonsterAbstract, "Invalid object passed to the evaluation function ", m_caName);
    const CSE_ALifeGroupAbstract* l_tpALifeGroupAbstract =
        smart_cast<const CSE_ALifeGroupAbstract*>(params.member());
    if (!l_tpALifeGroupAbstract)
        return (l_tpALifeMonsterAbstract->m_fMaxHealthValue);
    else
        return (l_tpALifeMonsterAbstract->m_fMaxHealthValue * l_tpALifeGroupAbstract->m_wCount);
}

u32 CPersonalMaxHealth::dwfGetDiscreteValue(
    const CNonALifeParams& params, u32 dwDiscretizationValue) const
{
    float fTemp = ffGetValue(params);
    if (fTemp <= m_fMinResultValue)
        return (0);
    else if (fTemp >= m_fMaxResultValue)
        return (dwDiscretizationValue - 1);
    else
    {
        if (fTemp <= 30)
            return (iFloor(1 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 50)
            return (iFloor(2 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 80)
            return (iFloor(3 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 100)
            return (iFloor(4 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 150)
            return (iFloor(5 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 250)
            return (iFloor(6 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 500)
            return (iFloor(7 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 750)
            return (iFloor(8 * float(dwDiscretizationValue) / 10 + .5f));
        return (iFloor(9 * float(dwDiscretizationValue) / 10 + .5f));
    }
}

u32 CPersonalMaxHealth::dwfGetDiscreteValue(
    const CALifeParams& params, u32 dwDiscretizationValue) const
{
    float fTemp = ffGetValue(params);
    if (fTemp <= m_fMinResultValue)
        return (0);
    else if (fTemp >= m_fMaxResultValue)
        return (dwDiscretizationValue - 1);
    else
    {
        if (fTemp <= 30)
            return (iFloor(1 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 50)
            return (iFloor(2 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 80)
            return (iFloor(3 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 100)
            return (iFloor(4 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 150)
            return (iFloor(5 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 250)
            return (iFloor(6 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 500)
            return (iFloor(7 * float(dwDiscretizationValue) / 10 + .5f));
        if (fTemp <= 750)
            return (iFloor(8 * float(dwDiscretizationValue) / 10 + .5f));
        return (iFloor(9 * float(dwDiscretizationValue) / 10 + .5f));
    }
}

float CEquipmentType::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    u32 result = params.member_item()->ef_equipment_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CEquipmentType::ffGetValue(const CALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    u32 result = params.member_item()->ef_equipment_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CItemDeterioration::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member_item())
    {
        const CWeapon* weapon = smart_cast<const CWeapon*>(params.member_item());
        if (weapon)
            return (1.f - weapon->GetCondition());

#pragma todo("Dima to Dima : Append ItemDeterioration with non-ALife non-weapon branch")
        return (0.f);
    }
    return (0.f);
}

float CItemDeterioration::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeInventoryItem* l_tpALifeInventoryItem =
        smart_cast<const CSE_ALifeInventoryItem*>(params.member_item());
    R_ASSERT2(l_tpALifeInventoryItem, "Non-item object specified for the ItemDeterioration evaluation function");
    return (l_tpALifeInventoryItem->m_fDeteriorationValue);
}

#ifndef NO_HUMAN_BRAIN
float CEquipmentPreference::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append EquipmentPreference with non-ALife branch")
        return (0);
    }
    return (0);
}

float CEquipmentPreference::ffGetValue(const CALifeParams& params) const
{
    CSE_ALifeHumanAbstract* l_tpALifeHumanAbstract =
        smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    R_ASSERT2(l_tpALifeHumanAbstract, "Non-human object in EquipmentPreference evaluation function");
    return (l_tpALifeHumanAbstract->brain()
                .m_cpEquipmentPreferences[ef_storage().m_pfEquipmentType->dwfGetDiscreteValue(params)]);
}

float CMainWeaponType::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    u32 result = params.member_item()->ef_main_weapon_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CMainWeaponType::ffGetValue(const CALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    u32 result = params.member_item()->ef_main_weapon_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CMainWeaponPreference::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append MainWeaponPreference with non-ALife branch")
        return (0);
    }
    return (0);
}

float CMainWeaponPreference::ffGetValue(const CALifeParams& params) const
{
    CSE_ALifeHumanAbstract* l_tpALifeHumanAbstract =
        smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    R_ASSERT2(l_tpALifeHumanAbstract, "Non-human object in EquipmentPreference evaluation function");
    return (l_tpALifeHumanAbstract->brain()
                .m_cpMainWeaponPreferences[ef_storage().m_pfMainWeaponType->dwfGetDiscreteValue(
                    params, iFloor(ef_storage().m_pfMainWeaponType->ffGetMaxResultValue() + .5f))]);
}
#else
float CEquipmentPreference::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append EquipmentPreference with non-ALife branch")
        return (0);
    }
    return (0);
}

float CEquipmentPreference::ffGetValue(const CALifeParams& params) const
{
    CSE_ALifeHumanAbstract* l_tpALifeHumanAbstract =
        smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    R_ASSERT2(l_tpALifeHumanAbstract, "Non-human object in EquipmentPreference evaluation function");
    return (
        l_tpALifeHumanAbstract->m_cpEquipmentPreferences[ef_storage().m_pfEquipmentType->dwfGetDiscreteValue(params)]);
}

float CMainWeaponType::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    u32 result = params.member_item()->ef_main_weapon_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CMainWeaponType::ffGetValue(const CALifeParams& params) const
{
    VERIFY2(params.member_item(), "No object specified for evaluation function");
    u32 result = params.member_item()->ef_main_weapon_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CMainWeaponPreference::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append MainWeaponPreference with non-ALife branch")
        return (0);
    }
    return (0);
}

float CMainWeaponPreference::ffGetValue(const CALifeParams& params) const
{
    CSE_ALifeHumanAbstract* l_tpALifeHumanAbstract =
        smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    R_ASSERT2(l_tpALifeHumanAbstract, "Non-human object in EquipmentPreference evaluation function");
    return (l_tpALifeHumanAbstract->m_cpMainWeaponPreferences[
        ef_storage().m_pfMainWeaponType->dwfGetDiscreteValue(
            params, iFloor(ef_storage().m_pfMainWeaponType->ffGetMaxResultValue() + .5f))]);
}
#endif

float CItemValue::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append ItemValue with non-ALife branch")
        return (0);
    }
    return (0);
}

float CItemValue::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeInventoryItem* l_tpALifeInventoryItem =
        smart_cast<const CSE_ALifeInventoryItem*>(params.member_item());
    R_ASSERT2(l_tpALifeInventoryItem, "Non-item object specified for the ItemDeterioration evaluation function");
    return (float(l_tpALifeInventoryItem->m_dwCost));
}

#ifndef NO_HUMAN_BRAIN
float CWeaponAmmoCount::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append WeaponAmmoCount with non-ALife branch")
        return (0);
    }
    return (0);
}

float CWeaponAmmoCount::ffGetValue(const CALifeParams& params) const
{
    CSE_ALifeHumanAbstract* l_tpALifeHumanAbstract =
        smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    R_ASSERT2(l_tpALifeHumanAbstract, "Non-human object in WeaponAmmoCount evaluation function");
    return (l_tpALifeHumanAbstract->brain().objects().get_available_ammo_count(
        smart_cast<const CSE_ALifeItemWeapon*>(params.member_item()),
        l_tpALifeHumanAbstract->alife().m_temp_item_vector));
}
#else
float CWeaponAmmoCount::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
#pragma todo("Dima to Dima : Append WeaponAmmoCount with non-ALife branch")
        return (0);
    }
    return (0);
}

float CWeaponAmmoCount::ffGetValue(const CALifeParams& params) const
{
    CSE_ALifeHumanAbstract* l_tpALifeHumanAbstract =
        smart_cast<CSE_ALifeHumanAbstract*>(params.member());
    R_ASSERT2(l_tpALifeHumanAbstract, "Non-human object in WeaponAmmoCount evaluation function");
    return (l_tpALifeHumanAbstract->get_available_ammo_count(
        smart_cast<const CSE_ALifeItemWeapon*>(params.member_item()),
        l_tpALifeHumanAbstract->alife().m_temp_item_vector));
}
#endif

u32 CWeaponAmmoCount::dwfGetDiscreteValue(
    const CNonALifeParams& params, u32 dwDiscretizationValue) const
{
    float fTemp = ffGetValue(params);
    if (fTemp <= m_fMinResultValue)
        return (0);
    else if (fTemp >= m_fMaxResultValue)
        return (dwDiscretizationValue - 1);
    else
        return (dwDiscretizationValue - 1);
}

u32 CWeaponAmmoCount::dwfGetDiscreteValue(
    const CALifeParams& params, u32 dwDiscretizationValue) const
{
    float fTemp = ffGetValue(params);
    if (fTemp <= m_fMinResultValue)
        return (0);
    else if (fTemp >= m_fMaxResultValue)
        return (dwDiscretizationValue - 1);
    else
    {
        const CSE_ALifeItemWeapon* l_tpALifeItemWeapon =
            smart_cast<const CSE_ALifeItemWeapon*>(params.member_item());
        if (l_tpALifeItemWeapon && l_tpALifeItemWeapon->m_caAmmoSections)
        {
            string32 S;
            _GetItem(l_tpALifeItemWeapon->m_caAmmoSections, 0, S);
            u32 l_dwBoxSize = pSettings->r_s32(S, "box_size");
            if (fTemp <= 3 * l_dwBoxSize)
                return (iFloor(1 * float(dwDiscretizationValue) / 10 + .5f));
            return (iFloor(2 * float(dwDiscretizationValue) / 10 + .5f));
        }
        else
            return (dwDiscretizationValue - 1);
    }
}

float CEnemyAnomalyType::ffGetValue(const CNonALifeParams& params) const
{
    VERIFY2(params.enemy(), "No object specified for evaluation function");
    u32 result = params.enemy()->ef_anomaly_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CEnemyAnomalyType::ffGetValue(const CALifeParams& params) const
{
    VERIFY2(params.enemy(), "No object specified for evaluation function");
    u32 result = params.enemy()->ef_anomaly_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CDetectorType::ffGetValue(const CNonALifeParams& params) const
{
    if (params.member())
    {
        if (!params.member_item())
            return (0);
    }
    else
        return (0);

    u32 result;
    if (params.member()->natural_detector())
        result = params.member()->ef_detector_type();
    else
        result = params.member_item()->ef_detector_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CDetectorType::ffGetValue(const CALifeParams& params) const
{
    if (!params.member_item())
        return (0);

    VERIFY2(params.member(), "No object specified for evaluation function");
    u32 result;
    if (params.member()->natural_detector())
        result = params.member()->ef_detector_type();
    else
        result = params.member_item()->ef_detector_type();
    VERIFY(float(result) < m_fMaxResultValue + 1.f);
    return (float(result));
}

float CEnemyDistanceToGraphPoint::ffGetValue(const CNonALifeParams& params) const
{
    return (0);
}

float CEnemyDistanceToGraphPoint::ffGetValue(const CALifeParams& params) const
{
    const CSE_ALifeDynamicObject* l_tpALifeDynamicObject =
        smart_cast<const CSE_ALifeDynamicObject*>(params.enemy());
    R_ASSERT3(l_tpALifeDynamicObject, "Invalid object passed to the evaluation function ", m_caName);
    if (l_tpALifeDynamicObject->m_fDistance < 5.f)
        return (0);
    if (l_tpALifeDynamicObject->m_fDistance < 10.f)
        return (1);
    if (l_tpALifeDynamicObject->m_fDistance < 15.f)
        return (2);
    if (l_tpALifeDynamicObject->m_fDistance < 20.f)
        return (3);
    return (4);
}
