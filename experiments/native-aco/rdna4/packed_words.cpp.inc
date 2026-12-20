      // Reassemble two unchanged VGPRs without extracting their bytes.
      // Match only ordered, complete words. Let the normal use-count pass
      // retain extracts used elsewhere and remove only dead definitions.
      if (ctx.program->gfx_level == GFX12 && ctx.program->wave_size == 32 &&
          instr->definitions[0].regClass() == v2 && ops.size() == 8) {
         Operand words[2];
         bool match = true;
         for (unsigned i = 0; i < 8; ++i) {
            const Operand& byte = ops[i];
            if (!byte.isTemp() || byte.isFixed() || byte.regClass() != v1b) {
               match = false;
               break;
            }
            Instruction* extract = ctx.info[byte.tempId()].parent_instr;
            if (!extract || extract->opcode != aco_opcode::p_extract_vector ||
                extract->operands.size() != 2 || !extract->operands[0].isTemp() ||
                extract->operands[0].isFixed() || extract->operands[0].regClass() != v1 ||
                !extract->operands[1].isConstant() ||
                extract->operands[1].constantValue() != i % 4) {
               match = false;
               break;
            }
            const Operand& src = extract->operands[0];
            if (i % 4 == 0)
               words[i / 4] = src;
            else if (words[i / 4].tempId() != src.tempId()) {
               match = false;
               break;
            }
         }
         if (match)
            ops.assign(words, words + 2);
      }
