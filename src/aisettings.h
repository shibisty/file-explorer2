#pragma once

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;

// Раздел «ИИ» в настройках: модель для чата (Claude или OpenAI-совместимый сервис,
// в том числе локальные Ollama и LM Studio), права ИИ и MCP-сервер для внешних клиентов.
class AiSettings : public QWidget
{
    Q_OBJECT
public:
    explicit AiSettings(QWidget *parent = nullptr);

private:
    void loadProvider();
    void saveProvider();
    void refreshModels();
    void updateMcpState();

    QComboBox *m_provider;
    QLineEdit *m_baseUrl;
    QLineEdit *m_key;
    QComboBox *m_model;
    QLabel *m_modelStatus;
    QLabel *m_mcpState;
    QLabel *m_mcpLog;
    QLineEdit *m_token;
    bool m_loading = false;
};
