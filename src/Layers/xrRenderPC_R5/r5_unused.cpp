#include "stdafx.h"

// The shared code calls these, but there is nothing for them to do in R5: it has neither maps of shadows nor the
// indirect light of R2, the rays find both, and CDeferred draws the marks of the level.
namespace xray::render::RENDER_NAMESPACE
{
smapvis::smapvis() {}
smapvis::~smapvis() {}
void smapvis::invalidate() {}
void smapvis::rfeedback_static(dxRender_Visual* /*V*/) {}

void light::gi_generate() {}

void R_dsgraph_structure::render_wmarks() {}
} // namespace xray::render::RENDER_NAMESPACE
