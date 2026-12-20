   // E66, exclusive to the pinned paired producer. C and D are always
   // bound, including on waves where every D store is suppressed.
   if (program->gfx_level == GFX12 && program->wave_size == 32) {
      struct Load {
         Block* block;
         Instruction* ins;
      };
      std::vector<Load> c, d;
      for (Block& block : program->blocks) {
         for (auto& ins : block.instructions) {
            if (ins->opcode != aco_opcode::s_load_dwordx8 || ins->operands.size() != 2 ||
                !ins->operands[0].isTemp() || ins->operands[0].isFixed() ||
                ins->operands[0].regClass() != s2 || !ins->operands[1].isConstant() ||
                ins->definitions.size() != 1 || !ins->definitions[0].isTemp() ||
                ins->definitions[0].isFixed() || ins->definitions[0].regClass() != s8 ||
                ins->smem().sync.semantics != (semantic_private | semantic_can_reorder))
               continue;
            unsigned offset = ins->operands[1].constantValue();
            if (offset == 0xa0 || offset == 0xc0)
               (offset == 0xa0 ? c : d).push_back({&block, ins.get()});
         }
      }
      auto eligible = [&]() {
         if (c.size() != 1 || d.size() != 4)
            return false;
         // Strict forward paths only. Prove the C load dominates each D use.
         std::vector<bool> covered(program->blocks.size());
         covered[c[0].block->index] = true;
         for (const Block& block : program->blocks) {
            if (block.index <= c[0].block->index || block.linear_preds.empty())
               continue;
            bool all = true;
            for (unsigned pred : block.linear_preds)
               all &= pred < block.index && covered[pred];
            covered[block.index] = all;
         }
         for (Load load : d) {
            Instruction* ins = load.ins;
            if (!covered[load.block->index] || load.block == c[0].block ||
                ins->operands[0].tempId() != c[0].ins->operands[0].tempId() ||
                !(ins->smem().sync == c[0].ins->smem().sync) ||
                memcmp(&ins->smem().cache, &c[0].ins->smem().cache, sizeof(ins->smem().cache)))
               return false;
            unsigned uses = 0;
            for (const Block& block : program->blocks) {
               for (const auto& user : block.instructions) {
                  for (const Operand& op : user->operands) {
                     if (!op.isTemp() || op.tempId() != ins->definitions[0].tempId())
                        continue;
                     if (&block != load.block || user->opcode != aco_opcode::image_store ||
                         &op != &user->operands[0] || op.isFixed())
                        return false;
                     ++uses;
                  }
               }
            }
            if (uses != 1)
               return false;
         }
         return true;
      };
      if (eligible()) {
         Temp shared = d[0].ins->definitions[0].getTemp();
         auto find = [](Load load) {
            auto& code = load.block->instructions;
            return std::find_if(code.begin(), code.end(),
                                [&](const auto& p) { return p.get() == load.ins; });
         };
         for (Load load : d) {
            for (auto& user : load.block->instructions) {
               if (user->opcode == aco_opcode::image_store && user->operands[0].isTemp() &&
                   user->operands[0].tempId() == load.ins->definitions[0].tempId())
                  user->operands[0] = Operand(shared);
            }
            auto pos = find(load);
            if (load.ins == d[0].ins)
               c[0].block->instructions.insert(find(c[0]), std::move(*pos));
            load.block->instructions.erase(pos);
         }
      }
   }
