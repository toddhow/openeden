// The strength of the grass transmission (task 0413, `[Rendering] grass transmission`, `grass transmission strength`);
// 0 is off. Read by the object vertex stage (the vertex glow of task 0390 steps aside) and fragment stage (the per pixel
// term), under INSTANCE_TINT and the grass material mark only. Id and name are in Resource::settingsConstantTable.
#ifndef LIB_MATERIAL_GRASSTRANSMISSIONSETTINGS_SLANG
#define LIB_MATERIAL_GRASSTRANSMISSIONSETTINGS_SLANG

[vk::constant_id(1118)] const float cGrassTransmission = 0.0;
// The gain of the lobe: the same as task 0390's kGrassTransmissionGain (lib/groundcover.slang, which the fragment stage does
// not import); CPU twin components/render/grasstransmission.hpp.
static const float kGrassPassGain = 1.2;

#endif
