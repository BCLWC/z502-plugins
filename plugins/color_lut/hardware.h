/* What the colour hardware of the Z50II does with our settings: measured with 17 known settings and photos of a chart of
 * 336 colours, Picture Control Standard, 2026-12-29.
 *
 *   signal of the picture (black is at 0.03, white at 0.84)
 *   -> our matrix, in linear light: (signal - BLACK) squared -> our curves
 *   -> brightness and two colour differences, with weights of its own
 *   -> brightness through `brightness`, colour differences times `vividness`
 *   -> our hue sectors, the brightness rows times SECTOR_LIGHT
 *   -> the mix of the colour differences of the photo: MIX
 *
 * The 32 hue sectors do not go around the circle. Each quarter has eight, all counted from the blue axis (Cb) on.
 * The camera has two sets of them and mixes what they give, in a proportion that depends on the picture. The Port writes
 * ours into both, so it does not matter. For the photos of the chart they were in one alone: 0.5724 of their effect. */
#ifndef HARDWARE_H
#define HARDWARE_H
#define BLACK 0.0593f
#define WEIGHT_R 0.1467f
#define WEIGHT_G 0.8657f
#define WEIGHT_B -0.0124f
#define SECTOR_LIGHT 1.0957f
/* Less of it in bright colours: found with 336 more colours, most of them bright blue, in four LUTs, 2026-12-30 */
#define LIGHT_LESS_FROM 0.6f
#define LIGHT_LESS 1.58f
static const float MIX[4] = {1.0f, -0.0554f, -0.0747f, 1.0250f}, UNMIX[4] = {1.0041f, 0.0543f, 0.0731f, 0.9795f};
static const float MIX_LIGHT[2] = {0.0594f, 0.2604f};       /* colour differences -> brightness of the photo */
/* Brightness after the curves -> brightness of the photo. It goes on below black and above white. */
static const float brightness[65] = {
    -0.0164f, -0.0061f, 0.0042f, 0.0145f, 0.0248f, 0.0366f, 0.0498f, 0.0631f, 0.0790f, 0.0979f,
    0.1168f, 0.1431f, 0.1710f, 0.1988f, 0.2307f, 0.2628f, 0.2948f, 0.3275f, 0.3603f, 0.3930f,
    0.4255f, 0.4565f, 0.4876f, 0.5186f, 0.5497f, 0.5758f, 0.5994f, 0.6230f, 0.6466f, 0.6703f,
    0.6939f, 0.7134f, 0.7315f, 0.7495f, 0.7676f, 0.7857f, 0.8037f, 0.8213f, 0.8348f, 0.8482f,
    0.8617f, 0.8751f, 0.8885f, 0.9020f, 0.9154f, 0.9255f, 0.9337f, 0.9420f, 0.9502f, 0.9585f,
    0.9668f, 0.9750f, 0.9833f, 0.9916f, 0.9998f, 1.0081f, 1.0163f, 1.0246f, 1.0329f, 1.0411f,
    1.0494f, 1.0577f, 1.0659f, 1.0742f, 1.0825f};
/* and back */
static const float brightness_inverse[65] = {
    0.0249f, 0.0486f, 0.0718f, 0.0903f, 0.1087f, 0.1243f, 0.1372f, 0.1501f, 0.1617f, 0.1705f,
    0.1792f, 0.1880f, 0.1968f, 0.2053f, 0.2129f, 0.2205f, 0.2282f, 0.2358f, 0.2434f, 0.2510f,
    0.2585f, 0.2659f, 0.2734f, 0.2808f, 0.2883f, 0.2957f, 0.3032f, 0.3107f, 0.3185f, 0.3264f,
    0.3343f, 0.3421f, 0.3500f, 0.3579f, 0.3657f, 0.3736f, 0.3818f, 0.3922f, 0.4025f, 0.4129f,
    0.4232f, 0.4335f, 0.4439f, 0.4542f, 0.4645f, 0.4755f, 0.4890f, 0.5025f, 0.5160f, 0.5295f,
    0.5431f, 0.5566f, 0.5701f, 0.5860f, 0.6042f, 0.6223f, 0.6405f, 0.6587f, 0.6768f, 0.6964f,
    0.7259f, 0.7555f, 0.7850f, 0.8145f, 0.8441f};
/* Brightness of the photo -> how much stronger its colours are than they were after the curves */
static const float vividness[65] = {
    1.1623f, 1.4573f, 1.8204f, 2.1805f, 2.6118f, 2.9020f, 3.0084f, 3.1187f, 3.2100f, 3.2540f,
    3.2987f, 3.3440f, 3.3899f, 3.4279f, 3.4320f, 3.4362f, 3.4403f, 3.4445f, 3.4487f, 3.4529f,
    3.4475f, 3.4397f, 3.4320f, 3.4242f, 3.4165f, 3.4088f, 3.4011f, 3.3911f, 3.3637f, 3.3366f,
    3.3097f, 3.2831f, 3.2566f, 3.2303f, 3.2043f, 3.1785f, 3.1525f, 3.1248f, 3.0974f, 3.0702f,
    3.0433f, 3.0166f, 2.9901f, 2.9638f, 2.9378f, 2.9113f, 2.8823f, 2.8536f, 2.8251f, 2.7970f,
    2.7691f, 2.7415f, 2.7141f, 2.6682f, 2.6060f, 2.5452f, 2.4859f, 2.4280f, 2.3714f, 2.3113f,
    2.2191f, 2.1306f, 2.0456f, 1.9639f, 1.8856f};
#endif
