namespace wraith::obf_tables {
struct Member {
    const char* srg;
    const char* name;
    const char* desc;
};

const Member k1_7_10_members[] = {
    {"field_70701_bs", "be", "F"},
    {"field_70702_br", "bd", "F"},
    {"field_71415_G", "x", "Z"},
    {"field_71432_P", "M", "Lbao;"},
    {"field_71439_g", "h", "Lbjk;"},
    {"field_71462_r", "n", "Lbdw;"},
    {"field_71474_y", "u", "Lbbj;"},
    {"field_74513_e", "h", "Z"},
    {"field_74515_c", "d", "Ljava/lang/String;"},
    {"func_145747_a", "a", "(Lfj;)V"},
    {"func_146269_k", "p", "()V"},
    {"func_146274_d", "k", "()V"},
    {"func_146282_l", "l", "()V"},
    {"func_147108_a", "a", "(Lbdw;)V"},
    {"func_71410_x", "B", "()Lbao;"},
    {"func_73863_a", "a", "(IIF)V"},
    {"func_73868_f", "d", "()Z"},
    {"func_74506_a", "a", "()V"},
    {"func_74510_a", "a", "(IZ)V"},
    {"field_74512_d", "g", "I"},
    {"field_151474_i", "i", "I"},
    {"func_74507_a", "a", "(I)V"},
    {"field_71429_W", "U", "I"},
    {"field_71467_ac", "ad", "I"},
    {"field_71476_x", "t", "Lazu;"},
    {"field_70159_w", "v", "D"},
    {"field_70179_y", "x", "D"},
    {"field_70122_E", "D", "Z"},
    {"field_70737_aN", "ax", "I"},
    {"field_70773_bE", "bq", "I"},
};


const Member k1_8_9_members[] = {
    {"field_70701_bs", "ba", "F"},
    {"field_70702_br", "aZ", "F"},
    {"field_71415_G", "w", "Z"},
    {"field_71432_P", "S", "Lave;"},
    {"field_71439_g", "h", "Lbew;"},
    {"field_71462_r", "m", "Laxu;"},
    {"field_71474_y", "t", "Lavh;"},
    {"field_74513_e", "h", "Z"},
    {"field_74515_c", "d", "Ljava/lang/String;"},
    {"func_145747_a", "a", "(Leu;)V"},
    {"func_146269_k", "p", "()V"},
    {"func_146274_d", "k", "()V"},
    {"func_146282_l", "l", "()V"},
    {"func_147108_a", "a", "(Laxu;)V"},
    {"func_71410_x", "A", "()Lave;"},
    {"func_73863_a", "a", "(IIF)V"},
    {"func_73868_f", "d", "()Z"},
    {"func_74506_a", "a", "()V"},
    {"func_74510_a", "a", "(IZ)V"},
    {"field_74512_d", "g", "I"},
    {"field_151474_i", "i", "I"},
    {"func_74507_a", "a", "(I)V"},
    {"field_71429_W", "ag", "I"},
    {"field_71467_ac", "ap", "I"},
    {"field_71476_x", "s", "Lauh;"},
    {"field_70159_w", "v", "D"},
    {"field_70179_y", "x", "D"},
    {"field_70122_E", "C", "Z"},
    {"field_70737_aN", "au", "I"},
    {"field_70773_bE", "bn", "I"},
};


struct Build {
    const char* minecraft;
    const char* version;
    const Member* members;
    size_t member_count;
};

const Build kBuilds[] = {
    {"bao", "1.7.10", k1_7_10_members, sizeof(k1_7_10_members) / sizeof(Member)},
    {"ave", "1.8.9", k1_8_9_members, sizeof(k1_8_9_members) / sizeof(Member)},
};
}
