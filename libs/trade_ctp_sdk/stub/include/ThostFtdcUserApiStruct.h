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
