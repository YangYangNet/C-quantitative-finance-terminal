#pragma once

#include <ThostFtdcUserApiStruct.h>

// 测试替身：不连接任何柜台，只在内存里按 6.7.11 的回调顺序驱动会话层。
class CThostFtdcTraderSpi {
 public:
  virtual ~CThostFtdcTraderSpi() = default;
  virtual void OnFrontConnected() {}
  virtual void OnFrontDisconnected(int) {}
  virtual void OnRspAuthenticate(CThostFtdcRspAuthenticateField*, CThostFtdcRspInfoField*, int,
                                 bool) {}
  virtual void OnRspUserLogin(CThostFtdcRspUserLoginField*, CThostFtdcRspInfoField*, int, bool) {}
  virtual void OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField*,
                                          CThostFtdcRspInfoField*, int, bool) {}
  virtual void OnRspOrderInsert(CThostFtdcInputOrderField*, CThostFtdcRspInfoField*, int, bool) {}
  virtual void OnErrRtnOrderInsert(CThostFtdcInputOrderField*, CThostFtdcRspInfoField*) {}
  virtual void OnRtnOrder(CThostFtdcOrderField*) {}
  virtual void OnRtnTrade(CThostFtdcTradeField*) {}
  virtual void OnRspQryOrder(CThostFtdcOrderField*, CThostFtdcRspInfoField*, int, bool) {}
  virtual void OnRspQryTrade(CThostFtdcTradeField*, CThostFtdcRspInfoField*, int, bool) {}
  virtual void OnRspQryTradingAccount(CThostFtdcTradingAccountField*, CThostFtdcRspInfoField*, int,
                                      bool) {}
  virtual void OnRspQryInvestorPosition(CThostFtdcInvestorPositionField*, CThostFtdcRspInfoField*,
                                        int, bool) {}
  virtual void OnRspOrderAction(CThostFtdcInputOrderActionField*, CThostFtdcRspInfoField*, int,
                                bool) {}
  virtual void OnErrRtnOrderAction(CThostFtdcOrderActionField*, CThostFtdcRspInfoField*) {}
  virtual void OnRspError(CThostFtdcRspInfoField*, int, bool) {}
};

class CThostFtdcTraderApi {
 public:
  virtual ~CThostFtdcTraderApi() = default;
  static CThostFtdcTraderApi* CreateFtdcTraderApi(const char* flow_path);
  virtual void RegisterSpi(CThostFtdcTraderSpi* spi) = 0;
  virtual void RegisterFront(char* front) = 0;
  virtual void SubscribePrivateTopic(int type) = 0;
  virtual void SubscribePublicTopic(int type) = 0;
  virtual void Init() = 0;
  virtual void Release() = 0;
  virtual int ReqAuthenticate(CThostFtdcReqAuthenticateField* req, int id) = 0;
  virtual int ReqUserLogin(CThostFtdcReqUserLoginField* req, int id) = 0;
  virtual int ReqSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField* req, int id) = 0;
  virtual int ReqOrderInsert(CThostFtdcInputOrderField* req, int id) = 0;
  virtual int ReqOrderAction(CThostFtdcInputOrderActionField* req, int id) = 0;
  virtual int ReqQryOrder(CThostFtdcQryOrderField* req, int id) = 0;
  virtual int ReqQryTrade(CThostFtdcQryTradeField* req, int id) = 0;
  virtual int ReqQryTradingAccount(CThostFtdcQryTradingAccountField* req, int id) = 0;
  virtual int ReqQryInvestorPosition(CThostFtdcQryInvestorPositionField* req, int id) = 0;
};
