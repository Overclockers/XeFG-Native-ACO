   // E38. Prefer reusing one activation fragment before switching tiles.
   // Run on SSA before liveness, allocation, hazard and wait insertion.
   // Never move memory, scalar, control-flow or fixed-register operations.
   if (program->gfx_level == GFX12 && program->wave_size == 32) {
      auto eligible = [](const Instruction* inst) {
         if (inst->opcode != aco_opcode::v_wmma_i32_16x16x16_iu8 ||
             inst->definitions.size() != 1 || inst->operands.size() != 3 ||
             !inst->definitions[0].isTemp() || inst->definitions[0].isFixed())
            return false;
         for (const Operand& op : inst->operands)
            if (op.isFixed() || !(op.isTemp() || op.isConstant()))
               return false;
         return true;
      };
      for (Block& block : program->blocks) {
         auto& code = block.instructions;
         for (unsigned pos = 1; pos < code.size(); ++pos) {
            if (!eligible(code[pos - 1].get()) || !eligible(code[pos].get()))
               continue;
            auto& prev = code[pos - 1];
            int best_score = -100;
            unsigned best = pos;
            for (unsigned next = pos; next < code.size() && next < pos + 16; ++next) {
               auto& candidate = code[next];
               if (!eligible(candidate.get()))
                  break;
               bool ready = true;
               for (unsigned j = pos; j < next; ++j)
                  for (const Operand& op : candidate->operands)
                     if (op.isTemp() && op.tempId() == code[j]->definitions[0].tempId())
                        ready = false;
               if (!ready)
                  continue;
               int score = 0;
               for (unsigned k = 0; k < 2; ++k) {
                  const Operand& op = candidate->operands[k];
                  const Operand& old = prev->operands[k];
                  if (op.isTemp() && old.isTemp() && op.tempId() == old.tempId())
                     score += k == 1 ? 4 : 1;
               }
               for (const Operand& op : candidate->operands) {
                  if (op.isTemp() && op.tempId() == prev->definitions[0].tempId())
                     score -= 8;
               }
               if (score > best_score) {
                  best = next;
                  best_score = score;
               }
            }
            if (best != pos)
               std::rotate(code.begin() + pos, code.begin() + best, code.begin() + best + 1);
         }
      }
   }
