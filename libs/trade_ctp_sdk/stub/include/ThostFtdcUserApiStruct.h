#pragma once

#include <ThostFtdcUserApiDataType.h>

struct CThostFtdcRspInfoField {
  TThostFtdcErrorIDType ErrorID;
  TThostFtdcErrorMsgType ErrorMsg;
};

struct CThostFtdcReqAuthenticateField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcUserIDType UserID;
  TThostFtdcProductInfoType UserProductInfo;
  TThostFtdcAuthCodeType AuthCode;
  TThostFtdcAppIDType AppID;
};

struct CThostFtdcRspAuthenticateField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcUserIDType UserID;
  TThostFtdcProductInfoType UserProductInfo;
  TThostFtdcAppIDType AppID;
  TThostFtdcAppTypeType AppType;
};

struct CThostFtdcReqUserLoginField {
  TThostFtdcDateType TradingDay;
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcUserIDType UserID;
  TThostFtdcProductInfoType UserProductInfo;
  TThostFtdcProductInfoType InterfaceProductInfo;
  TThostFtdcProductInfoType ProtocolInfo;
  TThostFtdcProductInfoType MacAddress;
  TThostFtdcProductInfoType LoginRemark;
  TThostFtdcPriceType MaxOrderRef;
  TThostFtdcTimeType LoginTime;
  TThostFtdcTimeType SHFETime;
  TThostFtdcTimeType DCETime;
  TThostFtdcTimeType CZCETime;
  TThostFtdcTimeType FFEXTime;
  TThostFtdcTimeType INETime;
  TThostFtdcUserIDType Password;
  TThostFtdcSystemNameType SystemName;
  TThostFtdcFrontIDType FrontID;
  TThostFtdcSessionIDType SessionID;
};

struct CThostFtdcRspUserLoginField {
  TThostFtdcDateType TradingDay;
  TThostFtdcTimeType LoginTime;
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcUserIDType UserID;
  TThostFtdcSystemNameType SystemName;
  TThostFtdcFrontIDType FrontID;
  TThostFtdcSessionIDType SessionID;
  TThostFtdcOrderRefType MaxOrderRef;
  TThostFtdcTimeType SHFETime;
  TThostFtdcTimeType DCETime;
  TThostFtdcTimeType CZCETime;
  TThostFtdcTimeType FFEXTime;
  TThostFtdcTimeType INETime;
};

struct CThostFtdcSettlementInfoConfirmField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcDateType ConfirmDate;
  TThostFtdcTimeType ConfirmTime;
  TThostFtdcSettlementIDType SettlementID;
  TThostFtdcAccountIDType AccountID;
  TThostFtdcCurrencyIDType CurrencyID;
};

struct CThostFtdcInputOrderField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcOrderRefType OrderRef;
  TThostFtdcUserIDType UserID;
  TThostFtdcOrderPriceTypeType OrderPriceType;
  TThostFtdcDirectionType Direction;
  TThostFtdcCombOffsetFlagType CombOffsetFlag;
  TThostFtdcCombHedgeFlagType CombHedgeFlag;
  TThostFtdcPriceType LimitPrice;
  TThostFtdcVolumeType VolumeTotalOriginal;
  TThostFtdcTimeConditionType TimeCondition;
  TThostFtdcVolumeConditionType VolumeCondition;
  TThostFtdcVolumeType MinVolume;
  TThostFtdcContingentConditionType ContingentCondition;
  TThostFtdcPriceType StopPrice;
  TThostFtdcForceCloseReasonType ForceCloseReason;
  TThostFtdcBoolType IsAutoSuspend;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcBoolType UserForceClose;
};

struct CThostFtdcOrderField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcOrderRefType OrderRef;
  TThostFtdcUserIDType UserID;
  TThostFtdcOrderPriceTypeType OrderPriceType;
  TThostFtdcDirectionType Direction;
  TThostFtdcCombOffsetFlagType CombOffsetFlag;
  TThostFtdcCombHedgeFlagType CombHedgeFlag;
  TThostFtdcPriceType LimitPrice;
  TThostFtdcVolumeType VolumeTotalOriginal;
  TThostFtdcTimeConditionType TimeCondition;
  TThostFtdcVolumeConditionType VolumeCondition;
  TThostFtdcVolumeType MinVolume;
  TThostFtdcContingentConditionType ContingentCondition;
  TThostFtdcPriceType StopPrice;
  TThostFtdcForceCloseReasonType ForceCloseReason;
  TThostFtdcBoolType IsAutoSuspend;
  TThostFtdcOrderSubmitStatusType OrderSubmitStatus;
  TThostFtdcDateType TradingDay;
  TThostFtdcOrderSysIDType OrderSysID;
  TThostFtdcOrderStatusType OrderStatus;
  TThostFtdcVolumeType VolumeTraded;
  TThostFtdcVolumeType VolumeTotal;
  TThostFtdcFrontIDType FrontID;
  TThostFtdcSessionIDType SessionID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcErrorMsgType StatusMsg;
  TThostFtdcSequenceNoType SequenceNo;
};

struct CThostFtdcTradeField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcOrderRefType OrderRef;
  TThostFtdcOrderSysIDType OrderSysID;
  TThostFtdcTradeIDType TradeID;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcDirectionType Direction;
  TThostFtdcOffsetFlagType OffsetFlag;
  TThostFtdcHedgeFlagType HedgeFlag;
  TThostFtdcPriceType Price;
  TThostFtdcVolumeType Volume;
  TThostFtdcDateType TradingDay;
  TThostFtdcTimeType TradeTime;
  TThostFtdcSequenceNoType SequenceNo;
};

struct CThostFtdcInputOrderActionField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcOrderActionRefType OrderActionRef;
  TThostFtdcOrderRefType OrderRef;
  TThostFtdcRequestIDType RequestID;
  TThostFtdcFrontIDType FrontID;
  TThostFtdcSessionIDType SessionID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcOrderSysIDType OrderSysID;
  TThostFtdcActionFlagType ActionFlag;
  TThostFtdcPriceType LimitPrice;
  TThostFtdcVolumeType VolumeChange;
  TThostFtdcUserIDType UserID;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcInvestUnitIDType InvestUnitID;
  TThostFtdcIPAddressType IPAddress;
  TThostFtdcMacAddressType MacAddress;
};

struct CThostFtdcOrderActionField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcOrderActionRefType OrderActionRef;
  TThostFtdcOrderRefType OrderRef;
  TThostFtdcRequestIDType RequestID;
  TThostFtdcFrontIDType FrontID;
  TThostFtdcSessionIDType SessionID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcOrderSysIDType OrderSysID;
  TThostFtdcActionFlagType ActionFlag;
  TThostFtdcPriceType LimitPrice;
  TThostFtdcVolumeType VolumeChange;
  TThostFtdcOrderActionStatusType OrderActionStatus;
  TThostFtdcUserIDType UserID;
  TThostFtdcErrorMsgType StatusMsg;
  TThostFtdcInstrumentIDType InstrumentID;
};

struct CThostFtdcQryOrderField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcOrderSysIDType OrderSysID;
};

struct CThostFtdcQryTradeField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcTradeIDType TradeID;
  TThostFtdcTimeType TradeTimeStart;
  TThostFtdcTimeType TradeTimeEnd;
};

// 字段顺序/类型与官方 6.7.11 对齐；只保留 SDK 解析所需的字段布局，
// 名称与偏移一致，测试替身不能自造字段名（否则真 SDK 编译会露馅）。
struct CThostFtdcTradingAccountField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcAccountIDType AccountID;
  TThostFtdcMoneyType PreMortgage;
  TThostFtdcMoneyType PreCredit;
  TThostFtdcMoneyType PreDeposit;
  TThostFtdcMoneyType PreBalance;
  TThostFtdcMoneyType PreMargin;
  TThostFtdcMoneyType InterestBase;
  TThostFtdcMoneyType Interest;
  TThostFtdcMoneyType Deposit;
  TThostFtdcMoneyType Withdraw;
  TThostFtdcMoneyType FrozenMargin;
  TThostFtdcMoneyType FrozenCash;
  TThostFtdcMoneyType FrozenCommission;
  TThostFtdcMoneyType CurrMargin;
  TThostFtdcMoneyType CashIn;
  TThostFtdcMoneyType Commission;
  TThostFtdcMoneyType CloseProfit;
  TThostFtdcMoneyType PositionProfit;
  TThostFtdcMoneyType Balance;
  TThostFtdcMoneyType Available;
  TThostFtdcMoneyType WithdrawQuota;
  TThostFtdcMoneyType Reserve;
  TThostFtdcDateType TradingDay;
  TThostFtdcSettlementIDType SettlementID;
  TThostFtdcMoneyType Credit;
  TThostFtdcMoneyType Mortgage;
  TThostFtdcMoneyType ExchangeMargin;
  TThostFtdcMoneyType DeliveryMargin;
  TThostFtdcMoneyType ExchangeDeliveryMargin;
  TThostFtdcMoneyType ReserveBalance;
  TThostFtdcCurrencyIDType CurrencyID;
  TThostFtdcMoneyType FundMortgageIn;
  TThostFtdcMoneyType FundMortgageOut;
  TThostFtdcMoneyType FundMortgageAvailable;
  TThostFtdcMoneyType MortgageableFund;
  TThostFtdcMoneyType SpecProductMargin;
  TThostFtdcMoneyType SpecProductFrozenMargin;
  TThostFtdcMoneyType SpecProductCommission;
  TThostFtdcMoneyType SpecProductFrozenCommission;
  TThostFtdcMoneyType SpecProductPositionProfit;
  TThostFtdcMoneyType SpecProductCloseProfit;
  TThostFtdcMoneyType SpecProductPositionProfitByAlg;
  TThostFtdcMoneyType SpecProductExchangeMargin;
  TThostFtdcBizTypeType BizType;
  TThostFtdcMoneyType FrozenSwap;
  TThostFtdcMoneyType RemainSwap;
  TThostFtdcMoneyType OptionValue;
};

struct CThostFtdcInvestorPositionField {
  TThostFtdcOldInstrumentIDType reserve1;
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcPosiDirectionType PosiDirection;
  TThostFtdcHedgeFlagType HedgeFlag;
  TThostFtdcPositionDateType PositionDate;
  TThostFtdcVolumeType YdPosition;
  TThostFtdcVolumeType Position;
  TThostFtdcVolumeType LongFrozen;
  TThostFtdcVolumeType ShortFrozen;
  TThostFtdcMoneyType LongFrozenAmount;
  TThostFtdcMoneyType ShortFrozenAmount;
  TThostFtdcVolumeType OpenVolume;
  TThostFtdcVolumeType CloseVolume;
  TThostFtdcMoneyType OpenAmount;
  TThostFtdcMoneyType CloseAmount;
  TThostFtdcMoneyType PositionCost;
  TThostFtdcMoneyType PreMargin;
  TThostFtdcMoneyType UseMargin;
  TThostFtdcMoneyType FrozenMargin;
  TThostFtdcMoneyType FrozenCash;
  TThostFtdcMoneyType FrozenCommission;
  TThostFtdcMoneyType CashIn;
  TThostFtdcMoneyType Commission;
  TThostFtdcMoneyType CloseProfit;
  TThostFtdcMoneyType PositionProfit;
  TThostFtdcPriceType PreSettlementPrice;
  TThostFtdcPriceType SettlementPrice;
  TThostFtdcDateType TradingDay;
  TThostFtdcSettlementIDType SettlementID;
  TThostFtdcMoneyType OpenCost;
  TThostFtdcMoneyType ExchangeMargin;
  TThostFtdcVolumeType CombPosition;
  TThostFtdcVolumeType CombLongFrozen;
  TThostFtdcVolumeType CombShortFrozen;
  TThostFtdcMoneyType CloseProfitByDate;
  TThostFtdcMoneyType CloseProfitByTrade;
  TThostFtdcVolumeType TodayPosition;
  TThostFtdcRatioType MarginRateByMoney;
  TThostFtdcRatioType MarginRateByVolume;
  TThostFtdcVolumeType StrikeFrozen;
  TThostFtdcMoneyType StrikeFrozenAmount;
  TThostFtdcVolumeType AbandonFrozen;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcVolumeType YdStrikeFrozen;
  TThostFtdcInvestUnitIDType InvestUnitID;
  TThostFtdcMoneyType PositionCostOffset;
  TThostFtdcVolumeType TasPosition;
  TThostFtdcMoneyType TasPositionCost;
  TThostFtdcInstrumentIDType InstrumentID;
  TThostFtdcMoneyType OptionValue;
};

struct CThostFtdcQryTradingAccountField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcCurrencyIDType CurrencyID;
  TThostFtdcBizTypeType BizType;
  TThostFtdcAccountIDType AccountID;
};

struct CThostFtdcQryInvestorPositionField {
  TThostFtdcBrokerIDType BrokerID;
  TThostFtdcInvestorIDType InvestorID;
  TThostFtdcOldInstrumentIDType reserve1;
  TThostFtdcExchangeIDType ExchangeID;
  TThostFtdcInvestUnitIDType InvestUnitID;
  TThostFtdcInstrumentIDType InstrumentID;
};
