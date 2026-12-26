////////////////////////////////////////////////////////////////////////////
//	Module 		: ef_storage.h
//	Created 	: 25.03.2002
//  Modified 	: 11.10.2002
//	Author		: Dmitriy Iassenev
//	Description : Evaluation functions storage class
////////////////////////////////////////////////////////////////////////////

#pragma once
#include "ef_base.h"
#define AI_MAX_EVALUATION_FUNCTION_COUNT 128

class CGameObject;
class CEntityAlive;
class CSE_ALifeSchedulable;
class CSE_ALifeObject;
class CBaseFunction;
class CPatternFunction;

class CDistanceFunction;
class CGraphPointType0;
class CEquipmentType;
class CItemDeterioration;
class CEquipmentPreference;
class CMainWeaponType;
class CMainWeaponPreference;
class CItemValue;
class CWeaponAmmoCount;
class CDetectorType;
class CPersonalHealthFunction;
class CPersonalMoraleFunction;
class CPersonalCreatureTypeFunction;
class CPersonalWeaponTypeFunction;
class CPersonalAccuracyFunction;
class CPersonalIntelligenceFunction;
class CPersonalRelationFunction;
class CPersonalGreedFunction;
class CPersonalAggressivenessFunction;
class CPersonalEyeRange;
class CPersonalMaxHealth;
class CEnemyHealthFunction;
class CEnemyCreatureTypeFunction;
class CEnemyWeaponTypeFunction;
class CEnemyEquipmentCostFunction;
class CEnemyRukzakWeightFunction;
class CEnemyAnomalityFunction;
class CEnemyEyeRange;
class CEnemyMaxHealth;
class CEnemyAnomalyType;
class CEnemyDistanceToGraphPoint;

class CEF_Storage;

template <typename T>
struct CEnemyFunction : public T
{
    IC CEnemyFunction(CEF_Storage* storage) : T(storage) {}

    template <typename P>
    IC float get_value(const P& params) const
    {
        P enemy_params;
        enemy_params.member() = params.enemy();
        enemy_params.member_item() = params.enemy_item();
        return T::ffGetValue(enemy_params);
    }

    virtual float ffGetValue(const CNonALifeParams& params) const { return get_value(params); }
    virtual float ffGetValue(const CALifeParams& params) const { return get_value(params); }
};

class CEF_Storage
{
public:
    typedef CEnemyFunction<CPersonalHealthFunction> CEnemyHealthFunction;
    typedef CEnemyFunction<CPersonalCreatureTypeFunction> CEnemyCreatureTypeFunction;
    typedef CEnemyFunction<CPersonalWeaponTypeFunction> CEnemyWeaponTypeFunction;
    typedef CEnemyFunction<CPersonalEyeRange> CEnemyEyeRange;
    typedef CEnemyFunction<CPersonalMaxHealth> CEnemyMaxHealth;

public:
    CNonALifeParams m_non_alife_params;
    CALifeParams m_alife_params;
    // primary functions
    CBaseFunction* m_fpaBaseFunctions[AI_MAX_EVALUATION_FUNCTION_COUNT];

    CDistanceFunction* m_pfDistance;
    CGraphPointType0* m_pfGraphPointType0;
    CEquipmentType* m_pfEquipmentType;
    CItemDeterioration* m_pfItemDeterioration;
    CEquipmentPreference* m_pfEquipmentPreference;
    CMainWeaponType* m_pfMainWeaponType;
    CMainWeaponPreference* m_pfMainWeaponPreference;
    CItemValue* m_pfItemValue;
    CWeaponAmmoCount* m_pfWeaponAmmoCount;
    CDetectorType* m_pfDetectorType;

    CPersonalHealthFunction* m_pfPersonalHealth;
    CPersonalMoraleFunction* m_pfPersonalMorale;
    CPersonalCreatureTypeFunction* m_pfPersonalCreatureType;
    CPersonalWeaponTypeFunction* m_pfPersonalWeaponType;
    CPersonalAccuracyFunction* m_pfPersonalAccuracy;
    CPersonalIntelligenceFunction* m_pfPersonalIntelligence;
    CPersonalRelationFunction* m_pfPersonalRelation;
    CPersonalGreedFunction* m_pfPersonalGreed;
    CPersonalAggressivenessFunction* m_pfPersonalAggressiveness;
    CPersonalEyeRange* m_pfPersonalEyeRange;
    CPersonalMaxHealth* m_pfPersonalMaxHealth;

    CEnemyHealthFunction* m_pfEnemyHealth;
    CEnemyCreatureTypeFunction* m_pfEnemyCreatureType;
    CEnemyWeaponTypeFunction* m_pfEnemyWeaponType;
    CEnemyEquipmentCostFunction* m_pfEnemyEquipmentCost;
    CEnemyRukzakWeightFunction* m_pfEnemyRukzakWeight;
    CEnemyAnomalityFunction* m_pfEnemyAnomality;
    CEnemyEyeRange* m_pfEnemyEyeRange;
    CEnemyMaxHealth* m_pfEnemyMaxHealth;
    CEnemyAnomalyType* m_pfEnemyAnomalyType;
    CEnemyDistanceToGraphPoint* m_pfEnemyDistanceToGraphPoint;

    // complex functions
    CPatternFunction* m_pfWeaponEffectiveness;
    CPatternFunction* m_pfCreatureEffectiveness;
    CPatternFunction* m_pfIntellectCreatureEffectiveness;
    CPatternFunction* m_pfAccuracyWeaponEffectiveness;
    CPatternFunction* m_pfFinalCreatureEffectiveness;
    CPatternFunction* m_pfVictoryProbability;
    CPatternFunction* m_pfEntityCost;
    CPatternFunction* m_pfExpediency;
    CPatternFunction* m_pfSurgeDeathProbability;
    CPatternFunction* m_pfEquipmentValue;
    CPatternFunction* m_pfMainWeaponValue;
    CPatternFunction* m_pfSmallWeaponValue;
    CPatternFunction* m_pfTerrainType;
    CPatternFunction* m_pfWeaponAttackTimes;
    CPatternFunction* m_pfWeaponSuccessProbability;
    CPatternFunction* m_pfEnemyDetectability;
    CPatternFunction* m_pfEnemyDetectProbability;
    CPatternFunction* m_pfEnemyRetreatProbability;
    CPatternFunction* m_pfAnomalyDetectProbability;
    CPatternFunction* m_pfAnomalyInteractProbability;
    CPatternFunction* m_pfAnomalyRetreatProbability;
    CPatternFunction* m_pfBirthPercentage;
    CPatternFunction* m_pfBirthProbability;
    CPatternFunction* m_pfBirthSpeed;

    CEF_Storage();
    virtual ~CEF_Storage();
    CBaseFunction* function(LPCSTR function) const;

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};
