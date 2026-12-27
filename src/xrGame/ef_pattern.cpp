////////////////////////////////////////////////////////////////////////////
//	Module 		: ef_pattern.cpp
//	Created 	: 25.03.2002
//  Modified 	: 11.10.2002
//	Author		: Dmitriy Iassenev
//	Description : Pattern based evaluation functions trained by supervised learning
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "ef_pattern.h"
#include "ef_primary.h"
#include "ai_space.h"
#include "Common/object_broker.h"
#include "ai_debug.h"
#include "ef_storage.h"

CPatternFunction::CPatternFunction(LPCSTR caFileName, CEF_Storage* storage) : CBaseFunction(storage)
{
    m_dwPatternCount = 0;
    m_dwVariableCount = 0;
    m_dwParameterCount = 0;
    m_dwaVariableTypes = 0;
    m_dwaAtomicFeatureRange = 0;
    m_dwaPatternIndexes = 0;
    m_tpPatterns = 0;
    m_faParameters = 0;
    vfLoadEF(caFileName);
}

CPatternFunction::~CPatternFunction()
{
    xr_free(m_dwaVariableTypes);
    xr_free(m_dwaAtomicFeatureRange);
    xr_free(m_dwaPatternIndexes);
    for (u32 i = 0; i < m_dwPatternCount; ++i)
        xr_free(m_tpPatterns[i].dwaVariableIndexes);
    xr_free(m_tpPatterns);
    xr_free(m_faParameters);
}

void CPatternFunction::vfLoadEF(LPCSTR caFileName)
{
    string_path caPath;
    if (!FS.exist(caPath, "$game_ai$", caFileName))
    {
        Msg("! Evaluation function : File not found \"%s\"", caPath);
        R_ASSERT(false);
        return;
    }

    IReader* F = FS.r_open(caPath);
    F->r(&m_tEFHeader, sizeof(SEFHeader));

    if (EFC_VERSION != m_tEFHeader.dwBuilderVersion)
    {
        FS.r_close(F);
        Msg("! Evaluation function (%s) : Not supported version of the Evaluation Function Contructor", caPath);
        R_ASSERT(false);
        return;
    }

    F->r(&m_dwVariableCount, sizeof(m_dwVariableCount));
    m_dwaAtomicFeatureRange = xr_alloc<u32>(m_dwVariableCount);
    ZeroMemory(m_dwaAtomicFeatureRange, m_dwVariableCount * sizeof(u32));
    u32* m_dwaAtomicIndexes = xr_alloc<u32>(m_dwVariableCount);
    ZeroMemory(m_dwaAtomicIndexes, m_dwVariableCount * sizeof(u32));

    for (u32 i = 0; i < m_dwVariableCount; ++i)
    {
        F->r(m_dwaAtomicFeatureRange + i, sizeof(u32));
        if (i)
            m_dwaAtomicIndexes[i] = m_dwaAtomicIndexes[i - 1] + m_dwaAtomicFeatureRange[i - 1];
    }

    m_dwaVariableTypes = xr_alloc<u32>(m_dwVariableCount);
    F->r(m_dwaVariableTypes, m_dwVariableCount * sizeof(u32));

    F->r(&m_dwFunctionType, sizeof(u32));

    F->r(&m_fMinResultValue, sizeof(float));
    F->r(&m_fMaxResultValue, sizeof(float));

    F->r(&m_dwPatternCount, sizeof(m_dwPatternCount));
    m_tpPatterns = xr_alloc<SPattern>(m_dwPatternCount);
    m_dwaPatternIndexes = xr_alloc<u32>(m_dwPatternCount);
    ZeroMemory(m_dwaPatternIndexes, m_dwPatternCount * sizeof(u32));
    m_dwParameterCount = 0;
    for (u32 i = 0; i < m_dwPatternCount; ++i)
    {
        if (i)
            m_dwaPatternIndexes[i] = m_dwParameterCount;
        F->r(&(m_tpPatterns[i].dwCardinality), sizeof(m_tpPatterns[i].dwCardinality));
        m_tpPatterns[i].dwaVariableIndexes = xr_alloc<u32>(m_tpPatterns[i].dwCardinality);
        F->r(m_tpPatterns[i].dwaVariableIndexes, m_tpPatterns[i].dwCardinality * sizeof(u32));
        u32 m_dwComplexity = 1;
        for (int j = 0; j < (int)m_tpPatterns[i].dwCardinality; ++j)
            m_dwComplexity *= m_dwaAtomicFeatureRange[m_tpPatterns[i].dwaVariableIndexes[j]];
        m_dwParameterCount += m_dwComplexity;
    }

    m_faParameters = xr_alloc<float>(m_dwParameterCount);
    F->r(m_faParameters, m_dwParameterCount * sizeof(float));
    FS.r_close(F);

    xr_free(m_dwaAtomicIndexes);

    ef_storage().m_fpaBaseFunctions[m_dwFunctionType] = this;

    _splitpath(caPath, 0, 0, m_caName, 0);

    // Msg			("* Evaluation function \"%s\" is successfully loaded",m_caName);
}

float CPatternFunction::ffEvaluate(const u32* variableValues) const
{
    float fResult = 0.0;
    for (u32 i = 0; i < m_dwPatternCount; ++i)
        fResult += m_faParameters[dwfGetPatternIndex(variableValues, i)];
    return (fResult);
}

template <typename P>
float CPatternFunction::ffGetValueImpl(const P& params) const
{
    u32* variableValues = static_cast<u32*>(xr_alloca(m_dwVariableCount * sizeof(u32)));

    for (u32 i = 0; i < m_dwVariableCount; ++i)
        variableValues[i] =
            ef_storage().m_fpaBaseFunctions[m_dwaVariableTypes[i]]->dwfGetDiscreteValue(params, m_dwaAtomicFeatureRange[i]);

#ifdef DEBUG
    if (psAI_Flags.test(aiFuncs))
    {
        float value = ffEvaluate(variableValues);
        string256 caString;

        int j = xr_sprintf(caString, sizeof(caString), "%32s (", m_caName);

        for (u32 i = 0; i < m_dwVariableCount; ++i)
            j += xr_sprintf(caString + j, sizeof(caString) - j, " %3d", variableValues[i] + 1);

        xr_sprintf(caString + j, sizeof(caString) - j, ") = %7.2f", value);
        Msg("- %s", caString);
        return (value);
    }
#endif

    return (ffEvaluate(variableValues));
}

float CPatternFunction::ffGetValue(const CNonALifeParams& params) const
{
    return ffGetValueImpl(params);
}

float CPatternFunction::ffGetValue(const CALifeParams& params) const
{
    return ffGetValueImpl(params);
}
