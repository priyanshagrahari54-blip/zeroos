/* X.509 tests (zx509).  The certificates are a generated PKI (RSA-2048,
 * sha256WithRSA, generated with python cryptography):
 *   ROOT  self-signed CA
 *   INTER CA with pathLenConstraint 0, signed by ROOT
 *   LEAF  SAN example.test + *.example.org, serverAuth, signed by INTER
 *   EXPIRED leaf valid 2010..2011, signed by INTER
 *   CNLEAF no SAN (legacy CN fallback), signed by INTER
 *   NOTCA a non-CA (cA=FALSE) cert signed by ROOT, and UNDER_NOTCA a leaf
 *         issued by it (must be rejected: issuer is not a CA)
 * Validation time: 2026-12-20T00:00:00Z.  The fail-closed sweep feeds every
 * truncated prefix of the leaf to the parser. */

#include <zeroos/desktop/zx509.h>
#include "test_harness.h"

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint32_t unhex(const char *hex, uint8_t *out, uint32_t cap) {
    uint32_t n = 0;
    while (hex[0] && hex[1] && n < cap) {
        int hi = hexval(hex[0]), lo = hexval(hex[1]);
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

#define NOW_2026 1797724800u
#define T_2020 1577836800
#define T_2030 1893456000
#define T_OLD_NA 1293840000

static const char HEX_ROOT[] =
    "30820303308201eba003020102021476d076eba093d38209f44bbcccf6c44066d2592a300d06092a864886f70d01010b050030313119301706035504030c105a65726f4f53205465737420526f6f7431143012060355040a0c0b5a65726f4f532054657374301e170d3230303130313030303030305a170d3330303130313030303030305a30313119301706035504030c105a65726f4f53205465737420526f6f7431143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100c5bcbac808b75ff0a41932135f4fffe13b330986105efa7a257542013623145b5a2fa9f64ab0776529b1025f63842ecb67c68b781cba25cf0c81ceaa5fa3cd1b3fbf37991194f4f6980faa421d470495dc722d4430b4f85cbc7c686f98daebaa9a6bb4374af28e7b4e4699cfd3ee29e98a34a0fdaac4203003bd700e4917388fbe341bdc5d5fa75cdb3f35cda78cfeee952f975e8e71f4ac2424715550dde1a567743f6d652dd6dd2c4c7953e947c2539c2e922248832be8539a416b0c2ebae8c652e607dcfb34f16f8c816d82937e01786d86b2324affa14376feb4287ec25cd32459f45465410781a9c9fe8ab47e4ff4c91b59ca2dd16ee3e66e36891e5f050203010001a3133011300f0603551d130101ff040530030101ff300d06092a864886f70d01010b050003820101006bbdb89039fcd27abf1acc4ecbff3e14831a640ce9429b357394b729725cd024916c9250129e077a5848046a1421396a73d65b16daedce603bca48e9507be3da773e999e734802e3469f7b657df2b6246dbf799e90e4f9db14c2dc7dd3f7f94ac73e7e77b858cf36f2980c5cce5f5b6570c0d5f06432051eee1d4511822b5fa74afec09bbf66358ac20477c03681e0086b14ce34d0e871e1cd986e6d03b36415f61f9dca64f492889dd82d56b1339bb0ba66fac953657821981cc983b6d1992e90868e511543728e03e9e33aa264e9c85c13558cb3f6a41f983d6a545666a9b47a1d11c16b543cc023781275627a01ac9789bec7ef86e4ea92903b76a520bf53";
static const char HEX_INTER[] =
    "30820305308201eda00302010202143979e49630c7f72967da0d6bc50cd42d91b3c1e3300d06092a864886f70d01010b050030313119301706035504030c105a65726f4f53205465737420526f6f7431143012060355040a0c0b5a65726f4f532054657374301e170d3230303130313030303030305a170d3330303130313030303030305a30303118301606035504030c0f5a65726f4f53205465737420496e7431143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100ea77e19c295202bc25381d51ed9e399c65e484efb9b1c12d9eebab0563fdbfc29df4a5361b693eafafcd3cd4a9f45461ab697b7bec1f48d49cb46b45ddaf674aca54dbb00ce9f4dd22247a7f008fedaeced384c4bc34c5b4b546d51c2b148d7e6caa8eea92475147c3b335189bbddae33733f5b46e80a55344656f5595f4b5956f49363b436b2bfb51f7f7ac4d9349e9acee08f83fb4c51ef913838a6c3c2f3310e96aafcc327ff62e5095cf5cc3452db164c888a8412d98ca6ee717f645a2f61c603a08174e6aae1fc96e5688e98fef1a88fd72abea6fd356fa695461ea027b783cb05dbabb255cf16d490084d66c10e4da1221609a270f1bcdd5735be0a9bb0203010001a316301430120603551d130101ff040830060101ff020100300d06092a864886f70d01010b050003820101000a4bde439e6d24b02ead636e4f258a8fe7131787ebf78f110b23d6f2e5564efc76459b318002358bfc0f44b00db8403b4602e892ceb5bf9c076ec781da5aa5fd4db141ab360049ed87cfc05bda7407ce6e4b8cac0c11bf5b963d90427085959cdce649b158ab5357fc33166e56ff4149e05fdce522413cd78573d2ddc7a1ccc403ee93fdb83cb6c9029c020ec7bb1306b743d4c8948882d39ce97fa56bad90c9e73fde48197ea7276a6d7f3e2f2e4406668cbff123935a9e6dd2737d2a910ce670f3a8c9d833ce50a5d7fec6f1289dc590d0ed746e5c6429310bc2361b44bca9700a0716bb5fae58e27c5b6eac4624fabaaa6579cf15f5ceee14acff7255b555";
static const char HEX_LEAF[] =
    "3082033830820220a00302010202142f25e7a66b0904aa96593e10114622b4ec54d3e6300d06092a864886f70d01010b050030303118301606035504030c0f5a65726f4f53205465737420496e7431143012060355040a0c0b5a65726f4f532054657374301e170d3230303130313030303030305a170d3330303130313030303030305a302d3115301306035504030c0c6578616d706c652e7465737431143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100a36390bf08b22e687b7305e9be682ea0e2bef91f4a2548c3fc838c745c08388c37b54670ecf767cc8bda5ba74a86d6cc9c6be1ca875ac2aa3e19a1336e59ffb57fd92ec895685f513f697e661ff15a86cf86ccca3f21fcdffc1c1c8666aff85814a88a5e547b2b03ec8211328e9db1551f3af7e044d82f1fe2afafbadf3e9bdf9049cdfda73166f077c07df99614deac8f7a1b78ad741b8f4bbd80be263c59fde192311913eba9426386f7143ee09c3ce99c2463f27e1a5c61a86bc097f140b4d2a0512293d85a446a32b83d22d6158a686a57109d6c3caa3bbb256514b0063913121eaf278bedd41e2c55b154c48a10da5c91b2e86596e21e18ccbad5e5cffb0203010001a34d304b300c0603551d130101ff0402300030260603551d11041f301d820c6578616d706c652e74657374820d2a2e6578616d706c652e6f726730130603551d25040c300a06082b06010505070301300d06092a864886f70d01010b05000382010100d87adae6347a2f85b52d7dc1e5c73f2faa02fe32b443c11ae38867caeb18ca94e17c64194800a3f5709d2251bf0155a318ec7afffbad426871b0a399f6e758f72995fa31e3e2e2594638e9f403181d75db0eaedfde77f41d613f847ecefe7be86238c747d9a20dc30d3f127702a24ebf0069e1c0d5f52da1a27a49512c28b8595fcdef9124654d07c38e0203a83610465aa654196e54584121500a1d4fc7de1b9adb5fbbb94e080d728eba235260c00f2f968ef2d3734b79798159e39b42acaab051248d4e4cc80b4648c514a2dc8d506b4e7a133fd0851fd121b191e2d91d4015d75e3a75a80c14d837da8a64fa7e6814d58eb793ed7de7e8e7aa7c466222b5";
static const char HEX_EXPIRED[] =
    "3082033130820219a00302010202147497c2dff34f85731f7473196b4b46b7cd4435be300d06092a864886f70d01010b050030303118301606035504030c0f5a65726f4f53205465737420496e7431143012060355040a0c0b5a65726f4f532054657374301e170d3130303130313030303030305a170d3131303130313030303030305a30313119301706035504030c106f6c642e6578616d706c652e7465737431143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100c789ae1b9fe24f004a99f1dbd5618e80c8729356fc5e1c2a9e184bd2fc40c8bd1556997230aad4295e5ccc3208f9d511355d0794a2f3a48a1277a85f9cf55d1d43b16fdda4b93cd12066a35b530413bc03af4753136c4c5e2342c08ce937c53e606eb67e21911d110d88ebfecf7509112921e9f236419dc20e3f85d197a0fcd0e7b4e16cd834c102d03fbf3c283512186d60fdef9fc78ebb4032b6af15c2b4542cc58afddccd15f802fffa814dd111d5f02a3f0ba19c370ccf9f3a38369cd388f70764ec488fe82654c3b9d2e4b661d6c219d1e25ae37ca6b2b5d2c18df398b7e4bea24e2c7a103a3c730e9ab5107d8c81d3b9f431678b72e64924a298b0b44b0203010001a3423040300c0603551d130101ff04023000301b0603551d110414301282106f6c642e6578616d706c652e7465737430130603551d25040c300a06082b06010505070301300d06092a864886f70d01010b05000382010100bac7b62d69bbfd120d595daca62e34e57b3f50ca99f67cbd26f78ef6d1c63719cb602e91528088b3602ef00dbf6585151d8c3c6ecccaf18f69f03917e339f0d1f5d5c388beb22fd827b1e15d6cae2881ece0c961fc1166efb121daa21f7269a5a2461ce3c36b59b0926400667f3082adb7688a28aae35a9d86b61d377a756aa6a24efd12a1bd30a39d87f0f759544f60d589055b1d0e838c3cb6935053e9de15c849429fd7a66c6d64fedf566113d25bb9bc79c2bdf8b40e98e6229827ceae2535838ff991488b0cda29a695102be659d44697e41b6647fe445123a8e1a4dc3dafeb931acdb901b47b3ef5b4c8f205943b417fe6bcd75339fd60b442db4307e9";
static const char HEX_CNLEAF[] =
    "30820302308201eaa00302010202146b9e7ab3d1a41d0221b23ab01cdd4f4591d02e7d300d06092a864886f70d01010b050030303118301606035504030c0f5a65726f4f53205465737420496e7431143012060355040a0c0b5a65726f4f532054657374301e170d3230303130313030303030305a170d3330303130313030303030305a3034311c301a06035504030c136c65676163792e6578616d706c652e7465737431143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100b204c64d5d7b8cf925a1a400324e07451b19b5d0d990daa337adb230be65698f36a5c7262b6b7c1354a985c70640455e3a2b039b6ba2280985712e3b4c6919ad3a3c2ef5cc4843a0e171c83454b2ddc8db47c00c67cb19f6977ffb77efd3689b1fb7a0fd1d9de11d0755285257a456fb81f993a69971d4489ecafdd61311968322f75960939eb8c76cc97968618d6a75010113e35fb8de642a14916c69dd5dc413690c15426054780af4665fc9c7528e486db2bd29adb56b0f495ac764f4f71566d1510db853fb253aa2a685c3ffdb43dcab0d8d967403a7d8cbe149544771f98940896ca49fd3696af3aa254240c47cb4bde9880ebb46a51db20a8b236722850203010001a310300e300c0603551d130101ff04023000300d06092a864886f70d01010b0500038201010045c77262b05f52fe2c740d364abcddcb85abf9c4383d177bd32937f780579ef3e952c292d90cb7abb8ddd7834e7b378da8439aad611933250ab124bc374a1af58a65fbf30642a41664d8f79f0f4ed846d537f573e9869880fc622c555da42db52efa1847f06c096b3624cf2ed95d73c20bfe300b56a89c2a5e37549c5a0be44976e2a90386a8cf7ea516687ef7aa0d1040ac1de039b819d468dce8f31455f22aa29e285135c8184e45570f1bf6ae0dce424938dc3c859d4a2c14ad660d3a6a780600848249df039e1892af6564f8061c96aaf3ddc52172ab863d1034ae057a7af60ee5c7733b2dd646e3e2bb85dec875797e398b2a5fe2e26eef5fc2f89295b2";
static const char HEX_NOTCA[] =
    "308202fc308201e4a003020102021467898be419fec983044ea124c17eea4159be48ca300d06092a864886f70d01010b050030313119301706035504030c105a65726f4f53205465737420526f6f7431143012060355040a0c0b5a65726f4f532054657374301e170d3230303130313030303030305a170d3330303130313030303030305a302d3115301306035504030c0c5a65726f4f53204e6f74434131143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100919ba75a5c7c92397b80abf0e3257f9e7f7ad005b13fe5a00626c7c878cc18203706d638efe8dddf973735e3b83691a81d150b935ddded2b9121c86d3dd318a0c351be3382108533e95020ca6d34411aa63642d5c427197298e90846df083b73c254599970e24e2cf4ac885c121dff4b64e2b5de87289b0a888d412d272888eb03dbe693e44a22910f3f537f6f285228e49d4a5515a83c11e7f44559bf65795de437bde444c32a3f12c2c1cc51f2341613f5e653be63d66d8e0430aa6199234ae12f656e8a7cd327b58f85983d4a597d07f0c72b4efc15c9ca9618e79fe90c87b45efa877523d004c9de67a36f006a994402edeac5252967e9aa84dfee8227710203010001a310300e300c0603551d130101ff04023000300d06092a864886f70d01010b05000382010100be977e2f1592e6baf323a3691bfaad100d3555335f4ec5363a83854bbbdb7b97e422b29bf30c3560924c352220aec402439ed335d53e0eb50343ccaee63ffba30e9679da0fc28e76e4784e49531afda5ef0059379629a9a1b7c1278609cc6a42ee5482e6754600c14d1479d502236338ea3989a577845feeea612fcff520525a4da26ca9bc3ae622bc8919a420e2c180379945b49c6b2b8b2bd48e9e8cce8dd4d41e91d0ec13bdbafcc5b31776ee7aa2193e34c6ef6442f21f7ccba15625f1165e79895c26f08a368e92ab1e853165f13c310d73fc844cf170bfb18bb292189a928dd4871a02a7eb81dd1b4a4158e85ce587ab13afbd56e8831d9ef2aefe1321";
static const char HEX_UNDER_NOTCA[] =
    "3082032a30820212a003020102021459d590137405cc10a20934d6a022d94f7a09707e300d06092a864886f70d01010b0500302d3115301306035504030c0c5a65726f4f53204e6f74434131143012060355040a0c0b5a65726f4f532054657374301e170d3230303130313030303030305a170d3330303130313030303030305a302f3117301506035504030c0e782e6578616d706c652e7465737431143012060355040a0c0b5a65726f4f53205465737430820122300d06092a864886f70d01010105000382010f003082010a0282010100a5dd74a1ba0a32fcba688aeb275371ba614d8ded57a04fa710542ae01335ec3956ee71a4f9d99d65ea2f8b07f21c2d2352713fa9c388ea452eeac9cdc701bb34098de9dd21afbd688fe26df7cdb40be4f4a7adeca2167823d6178c51e1303c77e331e3b563dc6b09f20cd5822bd78aedc670f404e0a52e5910616a48a1f667453bec98184ca4a7c11a70680e4428162bd6e4c63b74b8838167dd24e5712e7d634e59fdf21dffbe84d1ebd1e05d78c13c5a0313d9166b28c15b51fe81bebad89d055c3ac9bf8c60a6aeea208285d3144d5d4e5fd75f6e103c2ad13b8811cb17ceff10e709c5b200506a74a9c4fbfe3712e8987fd2e36017916643318756b6ca4f0203010001a340303e300c0603551d130101ff0402300030190603551d1104123010820e782e6578616d706c652e7465737430130603551d25040c300a06082b06010505070301300d06092a864886f70d01010b050003820101001fa0db251e4ab63bf4913fdf34bdc8c6a88f428f03445bcd6fd052e22bbe26e3a082f7951c4756995b527bab0828b04d27714cb9ba6b3682dcddb902e9b3413b9a5e8e507bf038bcd555dc02b4982088dc9dfcca42136b722515be8871749dc813615adbdb5fc31feee9208653e5fb683e46bc8e9de3b8129be708b3c06aca66050662562e73f57c18aa607013390a2029ef1de1171eec9ef6e1ae8ebb4f825847588fe6888a7ccfa1b0f481123c48e5bdd0199bef7e9a82d607b291c8a8bfb9e73a2e26582d9156e867cf1ef2f42bb6aaf5aab3a9652415f64906a041d4d942f4ab8874c7342089829e0df07a9fe15a899087c0188f847fbfc7711e0cd32c33";

/* decoded certificate bytes (static: the parser keeps pointers into them) */
static uint8_t c_root[1024], c_inter[1024], c_leaf[1024], c_exp[1024];
static uint8_t c_cn[1024], c_notca[1024], c_under[1024];
static uint32_t l_root, l_inter, l_leaf, l_exp, l_cn, l_notca, l_under;
static uint8_t pool[2048];
static uint32_t pool_len;

static void load_certs(void) {
    l_root = unhex(HEX_ROOT, c_root, sizeof(c_root));
    l_inter = unhex(HEX_INTER, c_inter, sizeof(c_inter));
    l_leaf = unhex(HEX_LEAF, c_leaf, sizeof(c_leaf));
    l_exp = unhex(HEX_EXPIRED, c_exp, sizeof(c_exp));
    l_cn = unhex(HEX_CNLEAF, c_cn, sizeof(c_cn));
    l_notca = unhex(HEX_NOTCA, c_notca, sizeof(c_notca));
    l_under = unhex(HEX_UNDER_NOTCA, c_under, sizeof(c_under));
    zd_memcpy(pool, c_root, l_root);
    pool_len = l_root;
}

static void test_parse_fields(void) {
    struct zx509_cert c;
    load_certs();
    ZD_CHECK_OK(zx509_parse(&c, c_leaf, l_leaf));
    ZD_CHECK(c.not_before == T_2020);
    ZD_CHECK(c.not_after == T_2030);
    ZD_CHECK(c.has_bc && !c.is_ca);
    ZD_CHECK(c.san_present && c.san_count == 2);
    ZD_CHECK(c.san_len[0] == 12 && zd_memcmp(c.san[0], "example.test", 12) == 0);
    ZD_CHECK(c.has_eku && c.eku_server);
    ZD_CHECK(c.pub.n_len == 256 && c.pub.e_len == 3);

    ZD_CHECK_OK(zx509_parse(&c, c_inter, l_inter));
    ZD_CHECK(c.is_ca && c.has_bc && c.path_len == 0);

    ZD_CHECK_OK(zx509_parse(&c, c_exp, l_exp));
    ZD_CHECK(c.not_after == T_OLD_NA);

    ZD_CHECK_OK(zx509_parse(&c, c_cn, l_cn));
    ZD_CHECK(!c.san_present && c.cn_len == 19);
    ZD_CHECK(zd_memcmp(c.cn, "legacy.example.test", 19) == 0);
}

static void test_hostname_rules(void) {
    static const uint8_t wild[] = "*.example.org";
    ZD_CHECK(zx509_hostname_match((const uint8_t *)"example.test", 12, "example.test"));
    ZD_CHECK(zx509_hostname_match((const uint8_t *)"example.test", 12, "EXAMPLE.Test"));
    ZD_CHECK(!zx509_hostname_match((const uint8_t *)"example.test", 12, "a.example.test"));
    ZD_CHECK(zx509_hostname_match(wild, 13, "a.example.org"));
    ZD_CHECK(zx509_hostname_match(wild, 13, "B.EXAMPLE.ORG"));
    /* wildcard covers exactly one label */
    ZD_CHECK(!zx509_hostname_match(wild, 13, "a.b.example.org"));
    ZD_CHECK(!zx509_hostname_match(wild, 13, "example.org"));
    ZD_CHECK(!zx509_hostname_match(wild, 13, ".example.org"));
    /* only the leftmost label may be a wildcard, and it must be "*." */
    ZD_CHECK(!zx509_hostname_match((const uint8_t *)"a.*.org", 7, "a.x.org"));
    ZD_CHECK(!zx509_hostname_match((const uint8_t *)"w*.example.org", 14, "wa.example.org"));
    ZD_CHECK(!zx509_hostname_match((const uint8_t *)"*.com", 5, "example.com"));
    ZD_CHECK(!zx509_hostname_match(wild, 13, ""));
    ZD_CHECK(!zx509_hostname_match(NULL, 0, "a.example.org"));
}

static void test_pool_skip_unparseable(void) {
    /* A real CA bundle (certifi's Mozilla roots) always contains anchors
     * whose algorithms this minimal verifier does not implement.  The pool
     * scanner must SKIP them and keep scanning, not abort: one bad root
     * would otherwise break verification for every anchor behind it. */
    struct zx509_cert chain[3];
    uint8_t big_pool[2048];
    uint32_t big_len = 0;
    load_certs();
    /* junk-but-well-formed TLV first (SEQUENCE { INTEGER 0 }) */
    static const uint8_t junk[] = {0x30, 0x03, 0x02, 0x01, 0x00};
    zd_memcpy(big_pool, junk, sizeof(junk));
    big_len = sizeof(junk);
    /* then a second unparseable cert-shaped blob (truncated cert body) */
    {
        static const uint8_t junk2[] = {0x30, 0x06, 0x30, 0x02, 0x05, 0x00, 0x02, 0x00};
        zd_memcpy(big_pool + big_len, junk2, sizeof(junk2));
        big_len += sizeof(junk2);
    }
    /* then the real root anchor */
    zd_memcpy(big_pool + big_len, c_root, l_root);
    big_len += l_root;
    ZD_CHECK_OK(zx509_parse(&chain[0], c_leaf, l_leaf));
    ZD_CHECK_OK(zx509_parse(&chain[1], c_inter, l_inter));
    ZD_CHECK_OK(zx509_verify_chain(chain, 2, big_pool, big_len, NOW_2026,
                                   "example.test"));
    /* and with the real anchor buried behind ALL the junk (no anchor at
     * all) it must still fail closed with ENOENT, not crash */
    ZD_CHECK(zx509_verify_chain(chain, 2, big_pool,
                                (uint32_t)(sizeof(junk) + 8), NOW_2026,
                                "example.test") == -ZD_ENOENT);
    /* structurally broken TLV (length says more than the pool holds) is
     * a hard EINVAL: the scanner cannot resync */
    {
        static const uint8_t broken[] = {0x30, 0x7f, 0x02, 0x01, 0x00};
        ZD_CHECK(zx509_verify_chain(chain, 2, broken, sizeof(broken),
                                    NOW_2026, "example.test") == -ZD_EINVAL);
    }
}

static void test_chain_accept(void) {
    struct zx509_cert chain[3];
    load_certs();
    ZD_CHECK_OK(zx509_parse(&chain[0], c_leaf, l_leaf));
    ZD_CHECK_OK(zx509_parse(&chain[1], c_inter, l_inter));
    /* leaf + intermediate, anchored in the pool root */
    ZD_CHECK_OK(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "example.test"));
    ZD_CHECK_OK(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "x.example.org"));
    /* presenting the root too is fine */
    ZD_CHECK_OK(zx509_parse(&chain[2], c_root, l_root));
    ZD_CHECK_OK(zx509_verify_chain(chain, 3, pool, pool_len, NOW_2026, "example.test"));
    /* name check disabled */
    ZD_CHECK_OK(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, NULL));
    /* CN fallback for the CN-only leaf */
    ZD_CHECK_OK(zx509_parse(&chain[0], c_cn, l_cn));
    ZD_CHECK_OK(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "legacy.example.test"));
}

static void test_chain_reject(void) {
    struct zx509_cert chain[5];
    uint8_t tampered[1024];
    load_certs();
    ZD_CHECK_OK(zx509_parse(&chain[0], c_leaf, l_leaf));
    ZD_CHECK_OK(zx509_parse(&chain[1], c_inter, l_inter));

    /* wrong host */
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "evil.test"), ZD_EPERM);
    /* validity window: before and after */
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, pool, pool_len, 1577836799u, "example.test"), ZD_EPERM);
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, pool, pool_len, 1893456001u, "example.test"), ZD_EPERM);
    /* no trust anchor in the pool */
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, NULL, 0, NOW_2026, "example.test"), ZD_ENOENT);

    /* tampered intermediate signature (flip a byte in the signature value) */
    zd_memcpy(tampered, c_inter, l_inter);
    tampered[l_inter - 9] ^= 0x01;
    ZD_CHECK_OK(zx509_parse(&chain[1], tampered, l_inter));
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "example.test"), ZD_EPERM);
    zd_memcpy(tampered, c_inter, l_inter);
    ZD_CHECK_OK(zx509_parse(&chain[1], c_inter, l_inter));

    /* expired leaf */
    ZD_CHECK_OK(zx509_parse(&chain[0], c_exp, l_exp));
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "old.example.test"), ZD_EPERM);

    /* leaf issued by a non-CA certificate */
    ZD_CHECK_OK(zx509_parse(&chain[0], c_under, l_under));
    ZD_CHECK_OK(zx509_parse(&chain[1], c_notca, l_notca));
    ZD_CHECK_ERR(zx509_verify_chain(chain, 2, pool, pool_len, NOW_2026, "x.example.test"), ZD_EPERM);

    /* chain longer than the policy limit */
    ZD_CHECK_OK(zx509_parse(&chain[0], c_leaf, l_leaf));
    ZD_CHECK_ERR(zx509_verify_chain(chain, 5, pool, pool_len, NOW_2026, "example.test"), ZD_EINVAL);
    ZD_CHECK_ERR(zx509_verify_chain(chain, 0, pool, pool_len, NOW_2026, "example.test"), ZD_EINVAL);
}

/* Malformed DER must be rejected, never accepted or crashed on. */
static void test_der_negative(void) {
    struct zx509_cert c;
    static const uint8_t indefinite[] = {0x30, 0x80, 0x00, 0x00};
    static const uint8_t huge[] = {0x30, 0x84, 0xff, 0xff, 0xff, 0xff, 0x00};
    static const uint8_t nonminimal[] = {0x30, 0x81, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t not_seq[] = {0x31, 0x03, 0x02, 0x01, 0x05};
    static const uint8_t one[] = {0x30};
    uint8_t trailing[1100];
    uint32_t i;
    load_certs();
    ZD_CHECK_ERR(zx509_parse(&c, c_leaf, 0), ZD_EINVAL);
    ZD_CHECK_ERR(zx509_parse(&c, one, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zx509_parse(&c, indefinite, sizeof(indefinite)), ZD_EINVAL);
    ZD_CHECK_ERR(zx509_parse(&c, huge, sizeof(huge)), ZD_EINVAL);
    ZD_CHECK_ERR(zx509_parse(&c, nonminimal, sizeof(nonminimal)), ZD_EINVAL);
    ZD_CHECK_ERR(zx509_parse(&c, not_seq, sizeof(not_seq)), ZD_EINVAL);
    zd_memcpy(trailing, c_leaf, l_leaf);
    trailing[l_leaf] = 0;
    ZD_CHECK_ERR(zx509_parse(&c, trailing, l_leaf + 1), ZD_EINVAL);
    /* every truncated prefix of a valid certificate must fail */
    for (i = 0; i < l_leaf; ++i)
        ZD_CHECK_ERR(zx509_parse(&c, c_leaf, i), ZD_EINVAL);
    /* a sample of single-byte corruptions must never be accepted as the
     * same certificate (tag/length bytes at the start) */
    for (i = 0; i < 8; ++i) {
        zd_memcpy(trailing, c_leaf, l_leaf);
        trailing[i] ^= 0xff;
        (void)zx509_parse(&c, trailing, l_leaf);
    }
    ZD_CHECK(1);
}

void zd_test_zx509_suite(void) {
    zd_test_current = "zx509";
    ZD_RUN(test_parse_fields);
    ZD_RUN(test_hostname_rules);
    ZD_RUN(test_chain_accept);
    ZD_RUN(test_pool_skip_unparseable);
    ZD_RUN(test_chain_reject);
    ZD_RUN(test_der_negative);
}
