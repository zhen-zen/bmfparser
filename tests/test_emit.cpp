//  SPDX-License-Identifier: GPL-2.0-only
//
//  test_emit.cpp
//  bmfparser
//
//  Unit tests for bmf_emit_mof() and bmf_emit_json() (compact 1B layout).

#include "bmfparser/bmf_emit.hpp"

#include <cstdio>
#include <cstring>
#include <string>

static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

static BmfString str(const char *s) {
    return BmfString { s, static_cast<uint32_t>(strlen(s)) };
}

static BmfQualifier make_bool_q(const char *name, bool v, uint32_t flavor = 0) {
    BmfQualifier q {};
    q.name = str(name);
    q.value.kind = BmfValueKind::Boolean;
    q.value.data_type = BmfDataType::Boolean;
    q.value.count = 1;
    q.value.b = v;
    q.flavor = flavor;
    return q;
}

static BmfQualifier make_i32_q(const char *name, int32_t v, uint32_t flavor = 0) {
    BmfQualifier q {};
    q.name = str(name);
    q.value.kind = BmfValueKind::Sint32;
    q.value.data_type = BmfDataType::Sint32;
    q.value.count = 1;
    q.value.i32 = v;
    q.flavor = flavor;
    return q;
}

static BmfQualifier make_str_q(const char *name, const char *v, uint32_t flavor = 0) {
    BmfQualifier q {};
    q.name = str(name);
    q.value.kind = BmfValueKind::String;
    q.value.data_type = BmfDataType::String;
    q.value.count = 1;
    q.value.str = str(v);
    q.flavor = flavor;
    return q;
}

static BmfQualifier make_i32_arr_q(const char *name, const int32_t *arr, uint32_t n) {
    BmfQualifier q {};
    q.name = str(name);
    q.value.kind = BmfValueKind::Sint32Array;
    q.value.data_type = BmfDataType::Sint32;
    q.value.is_array = true;
    q.value.count = n;
    q.value.i32_arr = arr;
    return q;
}

static BmfQualifier make_str_arr_q(const char *name, const BmfString *arr, uint32_t n) {
    BmfQualifier q {};
    q.name = str(name);
    q.value.kind = BmfValueKind::StringArray;
    q.value.data_type = BmfDataType::String;
    q.value.is_array = true;
    q.value.count = n;
    q.value.str_arr = arr;
    return q;
}

static void test_mof_and_compact_json() {
    // Two duplicate __Namespace instances
    BmfProperty ns1_prop {};
    ns1_prop.name = str("Name");
    ns1_prop.type = BmfDataType::String;
    ns1_prop.has_default = true;
    ns1_prop.default_value.kind = BmfValueKind::String;
    ns1_prop.default_value.data_type = BmfDataType::String;
    ns1_prop.default_value.str = str("dcim");

    BmfProperty ns2_prop = ns1_prop;
    ns2_prop.default_value.str = str("sysman");

    BmfClass inst1 {};
    inst1.is_instance = true;
    inst1.name = str("__Namespace");
    inst1.ns = str("\\\\.\\root");
    inst1.properties = &ns1_prop;
    inst1.property_count = 1;

    BmfClass inst2 {};
    inst2.is_instance = true;
    inst2.name = str("__Namespace");
    inst2.ns = str("\\\\.\\root\\dcim");
    inst2.properties = &ns2_prop;
    inst2.property_count = 1;

    // Class qualifiers
    BmfQualifier cls_quals[] = {
        make_bool_q("WMI", true, BMF_FLAVOR_TO_SUBCLASS),
        make_bool_q("Abstract", false),
        make_str_q("guid", "{5FB7F034-2C63-45E9-BE91-3D44E2C707E4}"),
    };

    // Properties: fixed byte array, variable object array, zipped ValueMap/Values, Values-only, ValueMap-only
    BmfQualifier sign_quals[] = {
        make_str_q("CIMTYPE", "uint8"),
        make_i32_q("MAX", 4),
        make_i32_q("WmiDataId", 1, BMF_FLAVOR_TO_INSTANCE | BMF_FLAVOR_TO_SUBCLASS),
    };
    BmfProperty p_sign {};
    p_sign.name = str("Sign");
    p_sign.type = BmfDataType::Uint8;
    p_sign.is_array = true;
    p_sign.has_array_max = true;
    p_sign.array_max = 4;
    p_sign.qualifiers = sign_quals;
    p_sign.qualifier_count = 3;

    static const int32_t vm_codes[] = { 0, 1 };
    static const BmfString vm_labels[] = { str("Success"), str("Failed") };
    BmfQualifier status_quals[] = {
        make_i32_arr_q("ValueMap", vm_codes, 2),
        make_str_arr_q("Values", vm_labels, 2),
    };
    BmfProperty p_status {};
    p_status.name = str("Status");
    p_status.type = BmfDataType::Sint32;
    p_status.qualifiers = status_quals;
    p_status.qualifier_count = 2;

    static const BmfString vo_labels[] = { str("Low"), str("High") };
    BmfQualifier vo_quals[] = { make_str_arr_q("Values", vo_labels, 2) };
    BmfProperty p_vo {};
    p_vo.name = str("Level");
    p_vo.type = BmfDataType::Uint32;
    p_vo.qualifiers = vo_quals;
    p_vo.qualifier_count = 1;

    static const BmfString mo_codes[] = { str("x"), str("y") };
    BmfQualifier mo_quals[] = { make_str_arr_q("ValueMap", mo_codes, 2) };
    BmfProperty p_mo {};
    p_mo.name = str("Code");
    p_mo.type = BmfDataType::String;
    p_mo.qualifiers = mo_quals;
    p_mo.qualifier_count = 1;

    BmfProperty props[] = { p_sign, p_status, p_vo, p_mo };

    // Method with merged params + return value
    BmfQualifier p0_quals[] = {
        make_bool_q("in", true),
        make_bool_q("out", true),
        make_i32_q("id", 0, BMF_FLAVOR_DISABLE_OVERRIDE | BMF_FLAVOR_TO_INSTANCE),
        make_str_q("CIMTYPE", "object:hpqBDataIn"),
    };
    BmfMethodParam mp {};
    mp.prop.name = str("Data");
    mp.prop.type = BmfDataType::Object;
    mp.prop.object_type = str("hpqBDataIn");
    mp.prop.qualifiers = p0_quals;
    mp.prop.qualifier_count = 4;
    mp.direction = BmfParamDirection::InOut;
    mp.id = 0;

    BmfQualifier m_quals[] = { make_i32_q("WmiMethodId", 7) };
    BmfMethod meth {};
    meth.name = str("Exec");
    meth.qualifiers = m_quals;
    meth.qualifier_count = 1;
    meth.params = &mp;
    meth.param_count = 1;
    meth.params_merged_by_id = true;
    meth.has_return_value = true;
    meth.return_value.name = str("ReturnValue");
    meth.return_value.type = BmfDataType::Sint32;

    BmfClass cls {};
    cls.is_instance = false;
    cls.name = str("MyClass");
    cls.superclass = str("Base");
    cls.ns = str("\\\\.\\root\\wmi");
    cls.has_class_flags = true;
    cls.class_flags = 64;
    cls.guid = str("5fb7f034-2c63-45e9-be91-3d44e2c707e4");
    cls.qualifiers = cls_quals;
    cls.qualifier_count = 3;
    cls.properties = props;
    cls.property_count = 4;
    cls.methods = &meth;
    cls.method_count = 1;

    BmfClass objects[] = { inst1, inst2, cls };
    BmfDocument doc {};
    doc.objects = objects;
    doc.object_count = 3;

    // --- Full MOF ---
    std::string mof = bmf_emit_mof(doc, BmfMofOptions { false });
    CHECK(mof.find("instance of __Namespace {\n  Name = \"dcim\";\n};") != std::string::npos);
    CHECK(mof.find("instance of __Namespace {\n  Name = \"sysman\";\n};") != std::string::npos);
    CHECK(mof.find("#pragma classflags(\"forceupdate\")") != std::string::npos);
    CHECK(mof.find("WMI : ToSubclass, Abstract(FALSE)") != std::string::npos);
    CHECK(mof.find("uint8 Sign[4];") != std::string::npos);
    CHECK(mof.find("ValueMap{0, 1}, Values{\"Success\", \"Failed\"}") != std::string::npos);
    CHECK(mof.find("sint32 Exec([in, out] hpqBDataIn Data);") != std::string::npos);

    // --- bmf2mof-compat MOF ---
    std::string compat = bmf_emit_mof(doc, BmfMofOptions { true });
    CHECK(compat.find("instance of ") == std::string::npos);
    CHECK(compat.find("ValueMap{") == std::string::npos);
    CHECK(compat.find("class MyClass : Base {") != std::string::npos);
    CHECK(compat.find("uint8 Sign[4];") != std::string::npos);

    // --- Compact JSON (1B) ---
    std::string json = bmf_emit_json(doc);
    CHECK(json.find("\"Instances\": [") != std::string::npos);
    CHECK(json.find("\"Name\": \"dcim\"") != std::string::npos);
    CHECK(json.find("\"Name\": \"sysman\"") != std::string::npos);
    CHECK(json.find("\"type\": \"uint8[4]\"") != std::string::npos);
    CHECK(json.find("\"type\": \"object:hpqBDataIn\"") != std::string::npos);
    CHECK(json.find("\"direction\": \"in, out\"") != std::string::npos);
    CHECK(json.find("\"return\": {") != std::string::npos);
    CHECK(json.find("\"0\": \"Success\"") != std::string::npos);
    CHECK(json.find("\"1\": \"Failed\"") != std::string::npos);
    CHECK(json.find("\"Values\": [\"Low\", \"High\"]") != std::string::npos);
    CHECK(json.find("\"ValueMap\": [\"x\", \"y\"]") != std::string::npos);
    // Redundant keys must be suppressed in compact 1B layout:
    CHECK(json.find("\"CIMTYPE\"") == std::string::npos);
    CHECK(json.find("\"MAX\"") == std::string::npos);
    CHECK(json.find("\"source_offset\"") == std::string::npos);
    CHECK(json.find("\"flavors\"") == std::string::npos);
    CHECK(json.find("\"quaifiers\"") == std::string::npos);
}

int main() {
    test_mof_and_compact_json();
    if (g_failures != 0) {
        fprintf(stderr, "FAILED: %d check(s)\n", g_failures);
        return 1;
    }
    printf("PASS: all emitter tests passed\n");
    return 0;
}
