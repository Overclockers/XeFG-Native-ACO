   // Pack four low bytes from two VGPRs containing pairs of 16-bit
   // values. Every selector is traced to its original extract. No
   // conversion, clamp or arithmetic instruction is moved across a block.
   if (program->gfx_level == GFX12 && program->wave_size == 32) {
      for (Block& block : program->blocks) {
         std::vector<Instruction*> extracts(program->peekAllocationId(), nullptr);
         decltype(block.instructions) code;
         code.reserve(block.instructions.size());
         for (aco_ptr<Instruction>& inst : block.instructions) {
            if (inst && inst->opcode == aco_opcode::p_extract_vector &&
                inst->definitions.size() == 1 && inst->definitions[0].isTemp())
               extracts[inst->definitions[0].tempId()] = inst.get();
            auto pack = [&]() {
               if (!inst || inst->opcode != aco_opcode::p_create_vector ||
                   inst->definitions.size() != 1 || inst->definitions[0].isFixed() ||
                   (inst->definitions[0].regClass() != v1 && inst->definitions[0].regClass() != v4) ||
                   inst->operands.size() != inst->definitions[0].bytes())
                  return;
               Operand words[8];
               for (unsigned i = 0; i < inst->operands.size(); ++i) {
                  const Operand& byte = inst->operands[i];
                  if (!byte.isTemp() || byte.isFixed() || byte.regClass() != v1b)
                     return;
                  Instruction* ex = extracts[byte.tempId()];
                  if (!ex || ex->pass_flags != inst->pass_flags ||
                      ex->operands.size() != 2 || !ex->operands[0].isTemp() ||
                      ex->operands[0].isFixed() || ex->operands[0].regClass() != v1 ||
                      !ex->operands[1].isConstant() ||
                      ex->operands[1].constantValue() != 2 * (i % 2))
                     return;
                  if (i % 2 == 0)
                     words[i / 2] = ex->operands[0];
                  else if (words[i / 2].tempId() != ex->operands[0].tempId())
                     return;
               }
               const unsigned count = inst->operands.size() / 4;
               for (unsigned i = 0; i < count; ++i) {
                  aco_ptr<Instruction> perm{
                     create_instruction(aco_opcode::v_perm_b32, Format::VOP3, 3, 1)};
                  perm->pass_flags = inst->pass_flags;
                  perm->operands[0] = words[2 * i + 1];
                  perm->operands[1] = words[2 * i];
                  perm->operands[2] = Operand::literal32(0x06040200);
                  Temp def = program->allocateTmp(v1);
                  perm->definitions[0] = Definition(def);
                  code.emplace_back(std::move(perm));
                  inst->operands[i] = Operand(def);
               }
               while (inst->operands.size() > count)
                  inst->operands.pop_back();
               if (count == 1)
                  inst->opcode = aco_opcode::p_parallelcopy;
            };
            pack();
            code.emplace_back(std::move(inst));
         }
         block.instructions = std::move(code);
      }
      const auto uses = dead_code_analysis(program);
      for (Block& block : program->blocks) {
         auto& code = block.instructions;
         code.erase(std::remove_if(code.begin(), code.end(), [&](const auto& inst) {
            return inst && inst->opcode == aco_opcode::p_extract_vector &&
                   is_dead(uses, inst.get());
         }), code.end());
      }
   }
