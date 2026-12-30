// Light beams and haze (docs/rt_fog): the grid shared by the trace (fog_trace.hlsl) and the picture (fog_combine.hlsl).
// 160 x 90 columns over the view (a little wider, for the frames a result is old), each cut into 40 cells that grow with
// the distance. Cell k of column x, y is a texel of an atlas of 8 x 5 tiles.

static const float2 kFogSize = float2(160.0, 90.0);
static const uint kFogCells = 40u;
static const uint kFogTiles = 8u; // in a row
static const float2 kFogAtlas = float2(1280.0, 450.0);
static const float kFogNear = 0.8; // the first cell starts at the eye
static const float kFogFar = 80.0;

float FogDepth(float cell) // where a cell starts
{
	return kFogNear * exp2(cell / float(kFogCells) * log2(kFogFar / kFogNear));
}

float FogCell(float depth)
{
	return log2(max(depth, 1e-4) / kFogNear) / log2(kFogFar / kFogNear) * float(kFogCells);
}

uint2 FogTile(uint cell)
{
	return uint2(cell % kFogTiles, cell / kFogTiles) * uint2(kFogSize);
}

// uv 0 to 1 across the grid; stays inside the tile
float2 FogUv(uint cell, float2 texel)
{
	return (float2(FogTile(cell)) + clamp(texel, 0.5, kFogSize - 0.5)) / kFogAtlas;
}
