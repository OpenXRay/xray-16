////////////////////////////////////////////////////////////////////////////
//	Module 		: ef_base.h
//	Created 	: 13.06.2003
//  Modified 	: 13.06.2003
//	Author		: Dmitriy Iassenev
//	Description : Base evaluation function class
////////////////////////////////////////////////////////////////////////////

#pragma once

#define OUT_MESSAGE(s1, s2) // Msg(s1,s2);

class CGameObject;
class CEntityAlive;
class CSE_ALifeSchedulable;
class CSE_ALifeObject;
class CEF_Storage;

template <typename T1, typename T2>
class CEF_Params
{
private:
    T1* m_member;
    T1* m_enemy;
    T2* m_member_item;
    T2* m_enemy_item;

public:
    IC CEF_Params() { clear(); }
    IC void clear()
    {
        m_member = 0;
        m_enemy = 0;
        m_member_item = 0;
        m_enemy_item = 0;
    }

    IC T1*& member() { return (m_member); }
    IC T1*& enemy() { return (m_enemy); }
    IC T2*& member_item() { return (m_member_item); }
    IC T2*& enemy_item() { return (m_enemy_item); }

    IC T1* member() const { return (m_member); }
    IC T1* enemy() const { return (m_enemy); }
    IC T2* member_item() const { return (m_member_item); }
    IC T2* enemy_item() const { return (m_enemy_item); }
};

typedef CEF_Params<const CEntityAlive, const CGameObject> CNonALifeParams;
typedef CEF_Params<CSE_ALifeSchedulable, const CSE_ALifeObject> CALifeParams;

class CBaseFunction
{
protected:
    float m_fMinResultValue;
    float m_fMaxResultValue;
    char m_caName[260];
    CEF_Storage* m_storage;

    template <typename P>
    IC u32 dwfGetDiscreteValueImpl(const P& params, u32 dwDiscretizationValue) const
    {
        float fTemp = ffGetValue(params);
        if (fTemp <= m_fMinResultValue)
            return (0);
        else if (fTemp >= m_fMaxResultValue)
            return (dwDiscretizationValue - 1);
        else
            return (iFloor((fTemp - m_fMinResultValue) / (m_fMaxResultValue - m_fMinResultValue) *
                    float(dwDiscretizationValue - 1) +
                .5f));
    }
public:
    CBaseFunction(CEF_Storage* storage)
    {
        m_storage = storage;
        VERIFY(m_storage);
        m_caName[0] = 0;
    };

    virtual ~CBaseFunction(){};

    IC CEF_Storage& ef_storage() const
    {
        VERIFY(m_storage);
        return (*m_storage);
    }

    virtual float ffGetValue(const CNonALifeParams& params) const = 0;
    virtual float ffGetValue(const CALifeParams& params) const = 0;


    virtual u32 dwfGetDiscreteValue(const CNonALifeParams& params, u32 dwDiscretizationValue = 2) const
    {
        return dwfGetDiscreteValueImpl(params, dwDiscretizationValue);
    }

    virtual u32 dwfGetDiscreteValue(const CALifeParams& params, u32 dwDiscretizationValue = 2) const
    {
        return dwfGetDiscreteValueImpl(params, dwDiscretizationValue);
    }

    IC float ffGetMaxResultValue() { return (m_fMaxResultValue); }
    IC float ffGetMinResultValue() { return (m_fMinResultValue); }
    IC LPCSTR Name() { return (m_caName); }

    CLASS_ID clsid_member(const CNonALifeParams& params) const;
    CLASS_ID clsid_member(const CALifeParams& params) const;
    CLASS_ID clsid_enemy(const CNonALifeParams& params) const;
    CLASS_ID clsid_enemy(const CALifeParams& params) const;
    CLASS_ID clsid_member_item(const CNonALifeParams& params) const;
    CLASS_ID clsid_member_item(const CALifeParams& params) const;
    CLASS_ID clsid_enemy_item(const CNonALifeParams& params) const;
    CLASS_ID clsid_enemy_item(const CALifeParams& params) const;
};
