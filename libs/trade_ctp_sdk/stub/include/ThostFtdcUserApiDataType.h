#pragma once

// 测试专用 CTP 交易 API 桩类型：字段名与 6.7.11 官方头一致，仅覆盖本项目用到的子集。
// 它不是厂商 SDK 的替代品，只让 CI 能编译/测试会话层与 --feed ctp，不代表联调通过。

typedef char TThostFtdcBrokerIDType[21];
typedef char TThostFtdcInvestorIDType[13];
typedef char TThostFtdcUserIDType[13];
typedef char TThostFtdcOrderRefType[13];
typedef char TThostFtdcOrderSysIDType[21];
typedef char TThostFtdcTradeIDType[21];
typedef char TThostFtdcInstrumentIDType[31];
typedef char TThostFtdcOldInstrumentIDType[31];
typedef double TThostFtdcRatioType;
typedef char TThostFtdcExchangeIDType[11];
typedef char TThostFtdcProductInfoType[11];
typedef char TThostFtdcAuthCodeType[17];
typedef char TThostFtdcAppIDType[33];
typedef char TThostFtdcDateType[9];
typedef char TThostFtdcTimeType[9];
typedef char TThostFtdcErrorMsgType[81];
typedef char TThostFtdcSystemNameType[41];
// 单字符枚举真实头里是 char（不是 char[1]），必须保持可赋值。
typedef char TThostFtdcActionFlagType;
typedef char TThostFtdcDirectionType;
typedef char TThostFtdcOrderPriceTypeType;
typedef char TThostFtdcOrderStatusType;
typedef char TThostFtdcOrderSubmitStatusType;
typedef char TThostFtdcCombOffsetFlagType[5];
typedef char TThostFtdcCombHedgeFlagType[5];
typedef char TThostFtdcOffsetFlagType;
typedef char TThostFtdcHedgeFlagType;
typedef char TThostFtdcTimeConditionType;
typedef char TThostFtdcVolumeConditionType;
typedef char TThostFtdcContingentConditionType;
typedef char TThostFtdcForceCloseReasonType;
typedef char TThostFtdcAppTypeType;
typedef char TThostFtdcOrderActionStatusType;
typedef char TThostFtdcIPAddressType[16];
typedef char TThostFtdcMacAddressType[21];

typedef int TThostFtdcErrorIDType;
typedef int TThostFtdcRequestIDType;
typedef int TThostFtdcFrontIDType;
typedef int TThostFtdcSessionIDType;
typedef int TThostFtdcSequenceNoType;
typedef int TThostFtdcVolumeType;
typedef double TThostFtdcPriceType;
typedef double TThostFtdcMoneyType;
typedef char TThostFtdcPosiDirectionType;
typedef char TThostFtdcHedgeFlagType;
typedef char TThostFtdcPositionDateType;
typedef char TThostFtdcBizTypeType;
typedef int TThostFtdcBoolType;
typedef int TThostFtdcSettlementIDType;
typedef char TThostFtdcOrderActionRefType[13];
typedef char TThostFtdcTraderIDType[21];
typedef char TThostFtdcInvestUnitIDType[17];
typedef char TThostFtdcAccountIDType[13];
typedef char TThostFtdcCurrencyIDType[4];
typedef char TThostFtdcParticipantIDType[11];

#define THOST_TERT_RESTART '0'
#define THOST_TERT_RESUME '1'
#define THOST_TERT_QUICK '2'

// 与官方 6.7.11 对齐：删除(撤单)='0'，'3' 是改单。
#define THOST_FTDC_AF_Delete '0'
#define THOST_FTDC_AF_Modify '3'
