   // E92b. Within one basic block, expose immutable descriptor loads to
   // normal scheduling early. No writes, fences, EXEC changes or branches
   // may be crossed. Check each moved operand against *all* crossed defs.
   const char* gpu = getenv("AMDGPU_GPU_ID");
   if (program->gfx_level == GFX12 && program->wave_size == 32 &&
       program->workgroup_size == 128 && gpu && !strcmp(gpu, "gfx1201")) {
      unsigned dots = 0, matrices = 0;
      for (const Block& block : program->blocks)
         for (const auto& p : block.instructions) {
            dots += p->opcode == aco_opcode::v_dot4_i32_iu8;
            matrices += p->opcode == aco_opcode::v_wmma_i32_16x16x16_iu8;
         }
      if (dots == 80 && matrices == 18) {
         unsigned moved = 0;
         for (Block& block : program->blocks) {
            auto& code = block.instructions;
            for (unsigned i = 1; i < code.size(); ++i) {
               Instruction* read = code[i].get();
               if ((read->opcode != aco_opcode::s_load_dwordx8 &&
                    read->opcode != aco_opcode::s_load_dwordx4) ||
                   read->smem().sync.semantics != (semantic_private | semantic_can_reorder) ||
                   read->definitions.size() != 1 || !read->definitions[0].isTemp() ||
                   read->definitions[0].isFixed() || read->operands.size() != 2 ||
                   !read->operands[0].isTemp() || read->operands[0].isFixed() ||
                   !read->operands[1].isConstant())
                  continue;
               unsigned at = i;
               while (at && i - at < 48) {
                  Instruction* prev = code[at - 1].get();
                  if (!prev->isVALU() && prev->opcode != aco_opcode::p_split_vector &&
                      prev->opcode != aco_opcode::p_create_vector &&
                      prev->opcode != aco_opcode::p_extract_vector)
                     break;
                  bool blocked = false;
                  for (const auto& def : prev->definitions)
                     blocked |= def.isFixed() || !def.isTemp() ||
                                def.tempId() == read->operands[0].tempId();
                  if (blocked)
                     break;
                  --at;
               }
               if (at != i) {
                  std::rotate(code.begin() + at, code.begin() + i, code.begin() + i + 1);
                  ++moved;
               }
            }
         }
         fprintf(stderr, "E92b descriptor loads moved=%u dots=%u wmma=%u\n", moved, dots, matrices);
      }
   }
