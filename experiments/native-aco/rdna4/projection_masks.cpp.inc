			// Only in the extra diagnostic DLL. One lane owns a 2x2 group.
			// A set bit means that D can be reconstructed from C at this pixel.
			std::array<UINT, 16> masks{};
			for (UINT y = 0; y < 2160; y += 2)
			{
				for (UINT x = 0; x < 3840; x += 2)
				{
					const UINT* q = p[c] + 3840 * y + x;
					const UINT mask = (q[0] >> 31) | ((q[1] >> 31) << 1) |
						((q[3840] >> 31) << 2) | ((q[3841] >> 31) << 3);
					++masks[mask];
				}
			}
			std::printf("projection_masks,%d,%d,%d", batch, phase, c);
			for (UINT n : masks) std::printf(",%u", n);
			std::puts("");
