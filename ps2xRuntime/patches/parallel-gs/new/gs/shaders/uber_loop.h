// Primitive loop of the ubershader, instantiated twice (PGS_LOOP_EAGER = 0/1).
void PGS_LOOP_NAME()
{
	for (int i = 0; i < tile.coarse_primitive_count; i += int(gl_SubgroupSize))
	{
		int prim_index = i + int(gl_SubgroupInvocationID);
		bool is_last_iteration = i + int(gl_SubgroupSize) >= tile.coarse_primitive_count;

		// Bin primitives to tile.
		bool binned_to_tile = false;
		uint bin_primitive_index;
		if (prim_index < tile.coarse_primitive_count)
		{
			bin_primitive_index = uint(coarse_primitive_list.data[tile.coarse_primitive_list_offset + prim_index]);
			binned_to_tile = primitive_intersects_tile(bin_primitive_index);
		}

		// Iterate per binned primitive, do per pixel work now.
		// Scalar loop.
		uvec4 work_ballot = subgroupBallot(binned_to_tile);
		bool has_work;

		do
		{
			has_work = any(notEqual(work_ballot, uvec4(0)));
			uint shade_primitive_index;
			ShadeResultEarly pixel;
			bool need_flush = false;

			if (has_work)
			{
				// Scalar data
				uint bit = subgroupBallotFindLSB(work_ballot);

				if (gl_SubgroupSize == 64)
				{
					if (bit >= 32)
						work_ballot.y &= work_ballot.y - 1;
					else
						work_ballot.x &= work_ballot.x - 1;
					// Uniform shuffle should be fine?
				}
				else
				{
					work_ballot.x &= work_ballot.x - 1;
				}

				// Uniform shuffle should be fine, even on wave64.
				shade_primitive_index = subgroupShuffle(bin_primitive_index, bit);
#if PGS_LOOP_EAGER
			}

			// Single resolve site. Resolve the pending pixel before evaluating the next primitive whenever that
			// primitive could need it resolved (non-opaque, or a Z interaction with a pending Z write), or at the end
			// of the list. Resolving early is always valid (the pending pixel is older), and the new pixel never has
			// to stay live across a resolve, which keeps register pressure down.
			{
				bool flush_first;
				if (has_work)
				{
					uint st = primitive_attr.data[shade_primitive_index].state;
					bool st_opaque = state_is_opaque(st);
					bool st_ztest = Z_SENSITIVE && state_is_z_test(st);
					bool st_zwrite = Z_SENSITIVE && state_is_z_write(st) && !(HAS_AA1 && state_is_multisample(st));
					// Only lanes inside the primitive's bounding box can be affected; elsewhere the pending pixel may
					// still be discarded later by an opaque overwrite, so leave it pending.
					ivec4 pbb = primitive_setup.data[shade_primitive_index].bb;
					bool in_bb = all(greaterThanEqual(tile.fb_pixel, pbb.xy)) && all(lessThanEqual(tile.fb_pixel, pbb.zw));
					flush_first = pending_shade_request.coverage > 0 && in_bb &&
						(!st_opaque || ((st_ztest || !st_zwrite) && pending_shade_request.z_write));
				}
				else
					flush_first = is_last_iteration && pending_shade_request.coverage > 0;

				if (subgroupAny(flush_first))
					shade_resolve();
			}

			if (has_work)
			{
#endif
				uint state_index = primitive_attr.data[shade_primitive_index].state;


				pixel = shade_early(shade_primitive_index);

				// Even if we need to update Z late, we can always test Z early,
				// since we don't support programmable depth output.
				// We cannot test Z early if there are pending Z writes in flight however ...
				// This can happen if we have an alpha-tested primitive in the pending queue.
				if (pixel.request.coverage > 0)
				{
					#if defined(FEEDBACK_COLOR) && FEEDBACK_COLOR
					coverage_count++;
					#endif

					// TODO: only write Z if full coverage
					// Check if it's safe to resolve Z immediately.
					if (pixel.request.z_test && !pending_shade_request.z_write)
					{
						pixel.request.z_test = false;

						if (z_test_coverage(pixel.request.z, pixel.request.z_greater))
						{
							if (pixel.request.z_write && pixel.opaque)
							{
								// Need to commit Z pixel early since otherwise,
								// future depth tests will not be correct.
								// We can defer color shading (which is the hard part) however.
								pixel.request.z_write = false;
								write_z(pixel.request.z);
							}
						}
						else
						{
							pixel.request.coverage = 0;
							pixel.request.z_write = false;
						}
					}
					else if (pixel.request.z_write && !pixel.request.z_test && pixel.opaque)
					{
						// Forcefully replace Z, since there is no test.
						// This pixel is also opaque, so any previous color shading is also irrelevant.
						pixel.request.z_write = false;
						pending_shade_request.z_write = false;
						write_z(pixel.request.z);
						#if defined(FEEDBACK_COLOR) && FEEDBACK_COLOR
						last_z_passed = true;
						#endif
					}

					// We might have to remove opaque flag.
					bool pending_z_write_can_affect_result =
						(pixel.request.z_test || !pixel.request.z_write) &&
						pending_shade_request.z_write;

					if (pending_z_write_can_affect_result)
					{
						// Demote the pixel to late-Z, it's no longer opaque and we cannot discard earlier pixels.
						// We need to somehow observe the previous results.
						pixel.opaque = false;
					}
				}

				if (pixel.request.coverage > 0)
				{
					need_flush = !pixel.opaque && pending_shade_request.coverage > 0;

					// If there is no hazard, we can overwrite the pending pixel.
					// If not, defer the update until we run a loop iteration.
					if (!need_flush)
					{
						set_pending_shade_request(pixel.request, shade_primitive_index);
						pixel.request.coverage = 0;
						pixel.request.z_write = false;
					}
				}
			}
#if !PGS_LOOP_EAGER
			else if (is_last_iteration)
			{
				// Last iteration.
				// Resolve any final pending shading request.
				need_flush = pending_shade_request.coverage > 0;
			}

			// Scalar branch
			if (subgroupAny(need_flush))
			{
				shade_resolve();
#ifndef ABL_NOREPEND
				if (has_work && pixel.request.coverage > 0)
					set_pending_shade_request(pixel.request, shade_primitive_index);
#endif
			}
#endif
		} while (has_work);
	}

}
