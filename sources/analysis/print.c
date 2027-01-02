#include "analysis.h"
#include "vector/vector.h"

void
print_register_mask(uint32_t mask)
{
	if (mask == 0)
	{
		printf("\033[90mnone\033[0m");
		return;
	}

	bool first = true;
	for (int i = 0; i < REGISTER_COUNT; i++)
	{
		if (mask & (1 << i))
		{
			if (!first)
			{
				printf(", ");
			}
			printf("\033[1;33m%s\033[0m", REGISTER_NAMES[i]);
			first = false;
		}
	}
}

void
print_block_registers(BasicBlock* bb)
{
	if (!bb)
	{
		return;
	}

	printf("\033[1;36m[Data-Flow Analysis - 0x%" PRIx64 "]\033[0m\n", bb->original_addr);

	printf("  \033[1mGEN\033[0m      (Read on entry) : ");
	print_register_mask(bb->regs_read);
	printf("\n");

	printf("  \033[1mKILL\033[0m     (Overwritten)   : ");
	print_register_mask(bb->regs_write);
	printf("\n");

	printf("  \033[1;31mLIVE-IN\033[0m  (Live on entry) : ");
	print_register_mask(bb->live_in);
	printf("\n");

	printf("  \033[1;32mLIVE-OUT\033[0m (Live on exit)  : ");
	print_register_mask(bb->live_out);
	printf("\n");
	printf("  \033[1mFLAGS\033[0m    (RFLAGS)        : R=%d W=%d | IN=%d OUT=%d\n",
		bb->flags_read, bb->flags_write, bb->flags_live_in, bb->flags_live_out);
	printf("------------------------------------------\n");
}

int
cmp_basic_block(void *a, void *b)
{
	BasicBlock *bb_a = (BasicBlock*)a;
	BasicBlock *bb_b = (BasicBlock*)b;
	return (bb_a->original_addr == bb_b->original_addr) ? 0 : (bb_a->original_addr < bb_b->original_addr ? -1 : 1);
}

void
print_indent(size_t depth)
{
	for (size_t i = 0; i < depth; i++)
	{
		printf("    ");
	}
}

static bool
is_high8(ZydisRegister reg)
{
	return (reg == ZYDIS_REGISTER_AH || reg == ZYDIS_REGISTER_CH ||
	        reg == ZYDIS_REGISTER_DH || reg == ZYDIS_REGISTER_BH);
}

static ZydisRegister
remap_reg_for_print(ZydisRegister orig_reg, const ZydisRegister rename_map[ZYDIS_REGISTER_MAX_VALUE])
{
	ZydisRegister canonical = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, orig_reg);
	if (canonical == ZYDIS_REGISTER_NONE)
	{
		return orig_reg;
	}

	ZydisRegister new_canon = rename_map[canonical];
	if (new_canon == ZYDIS_REGISTER_NONE || new_canon == canonical)
	{
		return orig_reg;
	}

	ZydisRegisterClass reg_class = ZydisRegisterGetClass(orig_reg);
	ZyanU8 hw_id = (ZyanU8)ZydisRegisterGetId(new_canon);
	ZydisRegister final_reg = ZYDIS_REGISTER_NONE;

	if (reg_class == ZYDIS_REGCLASS_GPR8)
	{
		if (is_high8(orig_reg))
		{
			return orig_reg;
		}
		final_reg = ZydisRegisterEncode(reg_class, (hw_id >= 4) ? (hw_id + 4) : hw_id);
	}
	else
	{
		final_reg = ZydisRegisterEncode(reg_class, hw_id);
	}

	return (final_reg != ZYDIS_REGISTER_NONE) ? final_reg : orig_reg;
}

static ZydisRegister
find_token_register(const ZydisDecodedInstruction *instr, const ZydisDecodedOperand *operands, const char *val)
{
	for (int i = 0; i < instr->operand_count; i++)
	{
		if (operands[i].type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			const char *name = ZydisRegisterGetString(operands[i].reg.value);
			if (name && strcmp(name, val) == 0)
			{
				return operands[i].reg.value;
			}
		}
		else if (operands[i].type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			if (operands[i].mem.base != ZYDIS_REGISTER_NONE)
			{
				const char *name = ZydisRegisterGetString(operands[i].mem.base);
				if (name && strcmp(name, val) == 0)
				{
					return operands[i].mem.base;
				}
			}
			if (operands[i].mem.index != ZYDIS_REGISTER_NONE)
			{
				const char *name = ZydisRegisterGetString(operands[i].mem.index);
				if (name && strcmp(name, val) == 0)
				{
					return operands[i].mem.index;
				}
			}
		}
	}
	return ZYDIS_REGISTER_NONE;
}

static bool
instr_has_reg_rename(const BasicBlock *bb, const MetaInstruction *m)
{
	for (int o = 0; o < m->instr.operand_count_visible; o++)
	{
		if (m->operands[o].type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			ZydisRegister r = m->operands[o].reg.value;
			if (remap_reg_for_print(r, bb->rename_map) != r)
			{
				return true;
			}
		}
		else if (m->operands[o].type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			if (m->operands[o].mem.base != ZYDIS_REGISTER_NONE &&
			    m->operands[o].mem.base != ZYDIS_REGISTER_RIP &&
			    remap_reg_for_print(m->operands[o].mem.base, bb->rename_map) != m->operands[o].mem.base)
			{
				return true;
			}
			if (m->operands[o].mem.index != ZYDIS_REGISTER_NONE &&
			    remap_reg_for_print(m->operands[o].mem.index, bb->rename_map) != m->operands[o].mem.index)
			{
				return true;
			}
		}
	}
	return false;
}

static bool
block_has_any_mutation(const BasicBlock *bb)
{
	if (!bb)
	{
		return false;
	}
	for (size_t i = 0; i < bb->meta_count; i++)
	{
		const MetaInstruction *m = &bb->meta[i];
		if (m->has_custom_request || m->is_junk || m->was_reordered || instr_has_reg_rename(bb, m))
		{
			return true;
		}
	}
	return false;
}

static void
render_tokens(BasicBlock* bb, const ZydisDecodedInstruction* instr, const ZydisDecodedOperand* operands,
              const ZydisFormatterToken* token, bool highlight_old, bool highlight_new,
              bool highlight_mnemonic, const ZydisRegister* orig_rename_map)
{
	const ZydisFormatterToken* t = token;

	while (ZYAN_TRUE)
	{
		ZydisTokenType type;
		ZyanConstCharPointer value;
		ZydisFormatterTokenGetValue(t, &type, &value);

		switch (type)
		{
			case ZYDIS_TOKEN_MNEMONIC: {
				if (highlight_mnemonic && highlight_old)
				{
					printf("\033[41;37m%s\033[0m", value);
				}
				else if (highlight_mnemonic && highlight_new)
				{
					printf("\033[42;30m%s\033[0m", value);
				}
				else
				{
					printf("\033[1;37m%s\033[0m", value);
				}
				break;
			}
			case ZYDIS_TOKEN_REGISTER: {
				ZydisRegister actual_reg = find_token_register(instr, operands, value);
				bool reg_changed = false;

				if (actual_reg != ZYDIS_REGISTER_NONE && (highlight_old || highlight_new))
				{
					if (highlight_old)
					{
						reg_changed = (remap_reg_for_print(actual_reg, bb->rename_map) != actual_reg);
					}
					else if (highlight_new && orig_rename_map)
					{
						ZydisRegister cano = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, actual_reg);
						for (int r = 0; r < ZYDIS_REGISTER_MAX_VALUE; r++)
						{
							if (orig_rename_map[r] == cano && cano != (ZydisRegister)r)
							{
								reg_changed = true;
								break;
							}
						}
					}
				}

				if (reg_changed && highlight_old)
				{
					printf("\033[41;37m%s\033[0m", value);
				}
				else if (reg_changed && highlight_new)
				{
					printf("\033[42;30m%s\033[0m", value);
				}
				else
				{
					printf("\033[33m%s\033[0m", value);
				}
				break;
			}
			case ZYDIS_TOKEN_IMMEDIATE:
				printf("\033[32m%s\033[0m", value);
				break;
			case ZYDIS_TOKEN_ADDRESS_ABS:
			case ZYDIS_TOKEN_DISPLACEMENT:
				printf("\033[35m%s\033[0m", value);
				break;
			default:
				printf("\033[0m%s", value);
				break;
		}

		if (ZYAN_FAILED(ZydisFormatterTokenNext(&t)))
		{
			break;
		}
	}
}

static void
print_hex_bytes(const uint8_t *bytes, uint8_t len)
{
	for (int b = 0; b < len; b++)
	{
		printf("\033[90m%02X\033[0m ", bytes[b]);
	}
	int pad = 30 - (len * 3);
	printf("%*s", (pad > 0 ? pad : 1), "");
}

static bool
encode_preview_instruction(const BasicBlock *bb, const MetaInstruction *m,
                           uint8_t out_bytes[15], uint8_t *out_len,
                           ZydisDecodedInstruction *out_instr, ZydisDecodedOperand *out_ops)
{
	ZydisEncoderRequest req;
	if (m->has_custom_request)
	{
		req = m->custom_request;
	}
	else if (!ZYAN_SUCCESS(ZydisEncoderDecodedInstructionToEncoderRequest(
			&m->instr, m->operands, m->instr.operand_count_visible, &req)))
	{
		return false;
	}

	for (ZyanU8 i = 0; i < req.operand_count; i++)
	{
		if (req.operands[i].type == ZYDIS_OPERAND_TYPE_REGISTER)
		{
			req.operands[i].reg.value = remap_reg_for_print(req.operands[i].reg.value, bb->rename_map);
		}
		else if (req.operands[i].type == ZYDIS_OPERAND_TYPE_MEMORY)
		{
			if (req.operands[i].mem.base != ZYDIS_REGISTER_NONE && req.operands[i].mem.base != ZYDIS_REGISTER_RIP)
			{
				req.operands[i].mem.base = remap_reg_for_print(req.operands[i].mem.base, bb->rename_map);
			}
			if (req.operands[i].mem.index != ZYDIS_REGISTER_NONE)
			{
				req.operands[i].mem.index = remap_reg_for_print(req.operands[i].mem.index, bb->rename_map);
			}
		}
	}

	ZyanUSize len = 15;
	if (!ZYAN_SUCCESS(ZydisEncoderEncodeInstruction(&req, out_bytes, &len)))
	{
		return false;
	}
	*out_len = (uint8_t)len;

	ZydisDecoder dec;
	ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
	return ZYAN_SUCCESS(ZydisDecoderDecodeFull(&dec, out_bytes, *out_len, out_instr, out_ops));
}

void
print_block_content(ZydisFormatter* formatter, BasicBlock* bb, size_t depth)
{
	MetaInstruction* current = bb->meta;
	ZyanU64 current_addr = bb->original_addr;
	uint8_t token_buffer[256];
	uint8_t new_token_buffer[256];

	for (size_t i = 0; i < bb->meta_count; i++)
	{
		const ZydisFormatterToken* token;
		bool has_reg_rename = instr_has_reg_rename(bb, current);
		bool has_sub = current->has_custom_request && !current->is_junk;
		bool is_junk = current->is_junk;
		bool is_reord = current->was_reordered;

		if (is_junk)
		{
			print_indent(depth);
			printf("\033[32m[+] \033[36m%04" PRIx64 "\033[0m: ", current_addr);
			print_hex_bytes(current->raw_bytes, current->length);
			if (ZYAN_SUCCESS(ZydisFormatterTokenizeInstruction(formatter, &current->instr, current->operands,
				current->instr.operand_count, token_buffer, sizeof(token_buffer), current_addr, &token, ZYAN_NULL)))
			{
				render_tokens(bb, &current->instr, current->operands, token, false, true, true, NULL);
			}
			printf("  \033[32m; [junk]\033[0m\n");
			current++;
			continue;
		}

		if (ZYAN_SUCCESS(ZydisFormatterTokenizeInstruction(formatter, &current->instr, current->operands,
			current->instr.operand_count, token_buffer, sizeof(token_buffer), current_addr, &token, ZYAN_NULL)))
		{
			if (has_reg_rename || has_sub)
			{
				/* Old instruction line (-) */
				print_indent(depth);
				printf("\033[31m[-] \033[36m%04" PRIx64 "\033[0m: ", current_addr);
				print_hex_bytes(current->raw_bytes, current->length);
				render_tokens(bb, &current->instr, current->operands, token,
				              has_reg_rename, false, has_sub, NULL);
				if (is_reord)
				{
					printf("  \033[36m; [reordered]\033[0m");
				}
				printf("\n");

				/* New instruction line (+) */
				uint8_t new_bytes[15];
				uint8_t new_len = 0;
				ZydisDecodedInstruction new_instr;
				ZydisDecodedOperand new_ops[ZYDIS_MAX_OPERAND_COUNT];
				const ZydisFormatterToken *new_token = NULL;

				print_indent(depth);
				printf("\033[32m[+] \033[36m%04" PRIx64 "\033[0m: ", current_addr);
				if (encode_preview_instruction(bb, current, new_bytes, &new_len, &new_instr, new_ops) &&
				    ZYAN_SUCCESS(ZydisFormatterTokenizeInstruction(formatter, &new_instr, new_ops,
				        new_instr.operand_count, new_token_buffer, sizeof(new_token_buffer),
				        current_addr, &new_token, ZYAN_NULL)))
				{
					print_hex_bytes(new_bytes, new_len);
					render_tokens(bb, &new_instr, new_ops, new_token,
					              false, true, has_sub, bb->rename_map);
				}
				else
				{
					print_hex_bytes(current->raw_bytes, current->length);
					render_tokens(bb, &current->instr, current->operands, token,
					              false, true, has_sub, bb->rename_map);
				}
				if (has_sub)
				{
					printf("  \033[32m; [sub]\033[0m");
				}
			}
			else
			{
				/* Normal / reordered instruction line */
				print_indent(depth);
				if (is_reord)
				{
					printf("\033[36m[~] %04" PRIx64 "\033[0m: ", current_addr);
				}
				else
				{
					printf("|   \033[36m%04" PRIx64 "\033[0m: ", current_addr);
				}
				print_hex_bytes(current->raw_bytes, current->length);
				render_tokens(bb, &current->instr, current->operands, token, false, false, false, NULL);
				if (is_reord)
				{
					printf("  \033[36m; [reordered]\033[0m");
				}
			}
		}
		else
		{
			print_indent(depth);
			printf("|   \033[36m%04" PRIx64 "\033[0m: ", current_addr);
			char buffer[256];
			ZydisFormatterFormatInstruction(formatter, &current->instr, current->operands,
				current->instr.operand_count, buffer, sizeof(buffer), current_addr, ZYAN_NULL);
			printf("%s", buffer);
		}

		printf("\n");
		current_addr += current->instr.length;
		current++;
	}
}

static void
print_graph_visual(Vector* cache, ZydisFormatter* formatter, BasicBlock* bb,
                   size_t depth, char* label, bool mutated_view)
{
	if (!bb)
	{
		return;
	}

	if (vector_find(cache, cmp_basic_block, bb) != NULL)
	{
		print_indent(depth);
		printf("\033[1;33m+-- %s\033[0m [Addr: 0x%" PRIx64 "] \033[1;31m(LOOP BACK TO 0x%" PRIx64 ")\033[0m\n",
		       label, bb->original_addr, bb->original_addr);
		return;
	}

	vector_push_back(cache, bb);

	bool has_mut = block_has_any_mutation(bb);

	print_indent(depth);
	printf("\033[1;32m+-- %s\033[0m [Addr: \033[1;34m0x%" PRIx64 "\033[0m] (%zu instrs)",
	       label, bb->original_addr, bb->meta_count);

	if (bb->is_target_loop_back || bb->is_fallthrough_loop_back)
	{
		printf(" \033[1;31m(LOOP BACK)\033[0m");
	}
	if (mutated_view && !has_mut)
	{
		printf(" \033[90m(unchanged)\033[0m");
	}
	printf("\n");

	if (!mutated_view || has_mut)
	{
		print_block_content(formatter, bb, depth);
	}

	if (bb->target)
	{
		print_indent(depth);
		printf("|   |\n");

		char* target_label = "JUMP TARGET";
		if (bb->meta_count > 0)
		{
			ZyanU32 last_mnemonic = bb->meta[bb->meta_count - 1].instr.mnemonic;
			if (last_mnemonic == ZYDIS_MNEMONIC_CALL)
			{
				target_label = "CALL TARGET";
			}
			else if (bb->fallthrough)
			{
				target_label = "JUMP (TRUE)";
			}
		}

		char final_label[256];
		if (bb->is_target_loop_back)
		{
			snprintf(final_label, sizeof(final_label), "%s [LOOP BACK]", target_label);
		}
		else
		{
			snprintf(final_label, sizeof(final_label), "%s", target_label);
		}

		print_graph_visual(cache, formatter, bb->target, depth + 1, final_label, mutated_view);
	}

	if (bb->fallthrough)
	{
		print_indent(depth);
		printf("|   |\n");

		char* ft_label = "FALLTHROUGH";
		if (bb->meta_count > 0)
		{
			ZyanU32 last_mnemonic = bb->meta[bb->meta_count - 1].instr.mnemonic;
			if (bb->target && last_mnemonic != ZYDIS_MNEMONIC_CALL)
			{
				ft_label = "JUMP (FALSE)";
			}
		}

		print_graph_visual(cache, formatter, bb->fallthrough, depth, ft_label, mutated_view);
	}
}

void
print_graph_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label)
{
	Vector *cache = vector_new(sizeof(BasicBlock*), 16);
	print_graph_visual(cache, formatter, bb, 0, label, false);
	vector_delete(cache);
}

void
print_mutated_cfg(ZydisFormatter* formatter, BasicBlock* bb, char* label)
{
	Vector *cache = vector_new(sizeof(BasicBlock*), 16);
	print_graph_visual(cache, formatter, bb, 0, label, true);
	vector_delete(cache);
}

void
__print_graph_registers(Vector* visited, BasicBlock* bb)
{
	if (!bb)
	{
		return;
	}

	if (vector_find(visited, cmp_basic_block, bb) != NULL)
	{
		return;
	}
	vector_push_back(visited, bb);

	print_block_registers(bb);

	if (bb->target)
	{
		__print_graph_registers(visited, bb->target);
	}
	if (bb->fallthrough)
	{
		__print_graph_registers(visited, bb->fallthrough);
	}
}

void
print_graph_registers(BasicBlock* bb)
{
	Vector* visited = vector_new(sizeof(BasicBlock*), 16);
	__print_graph_registers(visited, bb);
	vector_delete(visited);
}
