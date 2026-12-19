// Input coordinates include the one-pixel halo. Align the first live pixel
// to a 16-pixel segment. pitch includes the remaining left/right padding.
uint activationIndex(uint block, uint blocks, uint x, uint y, uint pitch) {
    uint column = x + 15;
#if REFINE_LAYOUT == 1
    return (y * blocks + block) * pitch + column;
#elif REFINE_LAYOUT == 2
    return (y * pitch + (column & ~15u)) * blocks + block * 16 + (column & 15u);
#else
#error Unsupported refinement tensor layout
#endif
}
