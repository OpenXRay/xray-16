#include "stdafx.h"

// The shaders of R5, for HW12. Those of the game are compiled in xrRenderPC_R4/r4_shaders.cpp, to read their constants.
namespace xray::render::RENDER_NAMESPACE
{
class CIncluder final : public ID3DInclude
{
public:
    HRESULT __stdcall Open(
        D3D_INCLUDE_TYPE /*type*/, LPCSTR file_name, LPCVOID /*parent*/, LPCVOID* data, UINT* size) override
    {
        // beside the shaders of the game, or from the folder of all shaders
        string_path path;
        strconcat(path, RImplementation.getShaderPath(), file_name);
        IReader* file = FS.r_open("$game_shaders$", path);
        if (!file)
            file = FS.r_open("$game_shaders$", file_name);
        if (!file)
            return E_FAIL;

        u8* text = xr_alloc<u8>(file->length());
        CopyMemory(text, file->pointer(), file->length());
        *data = text;
        *size = file->length();
        FS.r_close(file);
        return S_OK;
    }

    HRESULT __stdcall Close(LPCVOID data) override
    {
        void* text = const_cast<void*>(data);
        xr_free(text);
        return S_OK;
    }
};

HRESULT CRender::shader_load(pcstr file_name, pcstr text, size_t size, const D3D_SHADER_MACRO* defines, pcstr entry,
    pcstr target, u32 flags, ID3DBlob** code)
{
    // the text together with all that it includes: a shader that has changed must not come from the cache
    CIncluder includer;
    ID3DBlob* source = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT result = D3DPreprocess(text, size, "", defines, &includer, &source, &errors);
    const u32 source_crc = SUCCEEDED(result) ? crc32(source->GetBufferPointer(), source->GetBufferSize()) : 0;

    *code = nullptr;
    if (SUCCEEDED(result) && FS.exist(file_name))
    {
        IReader* file = FS.r_open(file_name);
        if (file->length() > 2 * sizeof(u32) && file->r_u32() == source_crc)
        {
            const u32 code_crc = file->r_u32();
            if (code_crc == crc32(file->pointer(), file->elapsed()))
            {
                R_CHK(D3DCreateBlob(file->elapsed(), code));
                CopyMemory((*code)->GetBufferPointer(), file->pointer(), file->elapsed());
            }
        }
        FS.r_close(file);
    }

    if (SUCCEEDED(result) && !*code)
    {
        _RELEASE(errors);
        if (target[3] >= '6')
            result = HW12.CompileShader(source, entry, target, code, &errors);
        else
            result = HW.D3DCompile(source->GetBufferPointer(), source->GetBufferSize(), "", nullptr, nullptr, entry,
                target, flags, 0, code, &errors);
        if (SUCCEEDED(result))
        {
            IWriter* file = FS.w_open(file_name);
            file->w_u32(source_crc);
            file->w_u32(crc32((*code)->GetBufferPointer(), (*code)->GetBufferSize()));
            file->w((*code)->GetBufferPointer(), (*code)->GetBufferSize());
            FS.w_close(file);
        }
    }

    if (FAILED(result))
    {
        Log("! ", file_name);
        if (errors)
            Log("! error: ", static_cast<pcstr>(errors->GetBufferPointer()));
        else
            Msg("! can't compile the shader, hr=0x%08x", result);
    }
    _RELEASE(errors);
    _RELEASE(source);
    return result;
}
} // namespace xray::render::RENDER_NAMESPACE
