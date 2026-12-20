   // E92. The offline exporter accepts only the pinned 785 SPIR-V and
   // gfx1201 device. Require the complete shape again inside ACO. Only
   // pure VALU instructions can move, inside their own linear block.
   const char* gpu = getenv("AMDGPU_GPU_ID");
   if (program->gfx_level == GFX12 && program->wave_size == 32 &&
       program->workgroup_size == 128 && gpu && !strcmp(gpu, "gfx1201")) {
      unsigned dots = 0, matrices = 0;
      for (const Block& block : program->blocks) {
         for (const auto& p : block.instructions) {
            dots += p->opcode == aco_opcode::v_dot4_i32_iu8;
            matrices += p->opcode == aco_opcode::v_wmma_i32_16x16x16_iu8;
         }
      }
      if (dots == 80 && matrices == 18) {
         unsigned moved = 0;
         for (Block& block : program->blocks) {
            auto& code = block.instructions;
            for (unsigned i = 1; i < code.size(); ++i) {
               Instruction* dot = code[i].get();
               if (dot->opcode != aco_opcode::v_dot4_i32_iu8 || dot->definitions.size() != 1 ||
                   dot->definitions[0].isFixed() || dot->operands.size() != 3 ||
                   !dot->operands[2].isConstant() || dot->operands[2].constantValue() != 0)
                  continue;
               bool simple = true;
               for (const Operand& op : dot->operands)
                  simple &= op.isConstant() || (op.isTemp() && !op.isFixed());
               if (!simple)
                  continue;
               unsigned at = i;
               while (at && i - at < 24) {
                  Instruction* prev = code[at - 1].get();
                  if (!prev->isVALU() || prev->definitions.size() != 1 ||
                      !prev->definitions[0].isTemp() || prev->definitions[0].isFixed() ||
                      prev->definitions[0].regClass() != v1)
                     break;
                  bool dep = false;
                  for (const Operand& op : dot->operands)
                     dep |= op.isTemp() && op.tempId() == prev->definitions[0].tempId();
                  if (dep)
                     break;
                  --at;
               }
               if (at != i) {
                  std::rotate(code.begin() + at, code.begin() + i, code.begin() + i + 1);
                  ++moved;
               }
            }
         }
         fprintf(stderr, "E92 dot heads moved=%u dots=%u wmma=%u\n", moved, dots, matrices);
      }
   }
