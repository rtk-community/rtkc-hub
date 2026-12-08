//! Liaison avec le récepteur. Le cœur ne fait que lire et écrire des octets ; la plateforme fournit
//! la liaison : port série et TCP sur ordinateur (ici), USB OTG, Bluetooth classique (SPP) et basse
//! consommation dans les applications mobiles, par [`OfferedLinks`].
//!
//! On n'écrit vers le récepteur que des trames RTCM3 valides (voir [`crate::corrections::RtcmFrame`]).

use std::future::Future;
use std::io;
use std::pin::Pin;
use std::sync::Arc;
use std::time::Duration;

use tokio::io::{AsyncRead, AsyncWrite};
use tokio::sync::{mpsc, Mutex};

use crate::config::Receiver;

/// Une liaison ouverte : octets du récepteur en lecture, corrections en écriture.
pub trait Link: AsyncRead + AsyncWrite + Send + Unpin {}
impl<T: AsyncRead + AsyncWrite + Send + Unpin> Link for T {}

pub type BoxLink = Box<dyn Link>;
pub type BoxFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;

/// Ouvre (et rouvre après une coupure) la liaison avec le récepteur.
pub trait Connector: Send + Sync {
    /// Libellé pour l'interface et les journaux.
    fn label(&self) -> String;
    fn connect(&self) -> BoxFuture<'_, io::Result<BoxLink>>;
}

const CONNECT_TIMEOUT: Duration = Duration::from_secs(10);

/// Port série de l'ordinateur (8N1).
pub struct SerialConnector {
    pub device: String,
    pub baud: u32,
}

impl Connector for SerialConnector {
    fn label(&self) -> String {
        format!("série {} à {} bauds", self.device, self.baud)
    }

    fn connect(&self) -> BoxFuture<'_, io::Result<BoxLink>> {
        Box::pin(async move {
            use tokio_serial::SerialPortBuilderExt;
            let port = tokio_serial::new(&self.device, self.baud)
                .open_native_async()
                .map_err(io::Error::other)?;
            Ok(Box::new(port) as BoxLink)
        })
    }
}

/// Récepteur ou passerelle en TCP (client).
pub struct TcpConnector {
    pub address: String,
}

impl Connector for TcpConnector {
    fn label(&self) -> String {
        format!("tcp {}", self.address)
    }

    fn connect(&self) -> BoxFuture<'_, io::Result<BoxLink>> {
        Box::pin(async move {
            let s = tokio::time::timeout(
                CONNECT_TIMEOUT,
                tokio::net::TcpStream::connect(&self.address),
            )
            .await
            .map_err(|_| io::Error::new(io::ErrorKind::TimedOut, "délai de connexion dépassé"))??;
            let _ = s.set_nodelay(true);
            Ok(Box::new(s) as BoxLink)
        })
    }
}

/// Liaison décrite par `rover.toml`.
pub fn from_config(r: &Receiver) -> Arc<dyn Connector> {
    match r {
        Receiver::Serial { device, baud } => Arc::new(SerialConnector {
            device: device.clone(),
            baud: *baud,
        }),
        Receiver::Tcp { address } => Arc::new(TcpConnector {
            address: address.clone(),
        }),
        Receiver::Mavlink {
            device: Some(device),
            baud,
            ..
        } => Arc::new(SerialConnector {
            device: device.clone(),
            baud: *baud,
        }),
        Receiver::Mavlink { address, .. } => Arc::new(TcpConnector {
            address: address.clone().unwrap_or_default(),
        }),
    }
}

/// Liaisons fournies par la plateforme (Bluetooth, USB OTG d'Android…) : la plateforme ouvre la
/// liaison elle-même et la remet au cœur par [`LinkOffer::offer`], à chaque (re)connexion. Le cœur
/// attend la suivante quand la précédente se ferme.
pub struct OfferedLinks {
    label: String,
    rx: Mutex<mpsc::Receiver<BoxLink>>,
}

/// Côté plateforme de [`OfferedLinks`].
#[derive(Clone)]
pub struct LinkOffer {
    tx: mpsc::Sender<BoxLink>,
}

impl LinkOffer {
    /// Remet une liaison ouverte au cœur. Erreur si le cœur est arrêté.
    pub async fn offer(&self, link: BoxLink) -> io::Result<()> {
        self.tx
            .send(link)
            .await
            .map_err(|_| io::Error::new(io::ErrorKind::BrokenPipe, "cœur du rover arrêté"))
    }
}

impl OfferedLinks {
    pub fn new(label: impl Into<String>) -> (Arc<Self>, LinkOffer) {
        let (tx, rx) = mpsc::channel(1);
        (
            Arc::new(Self {
                label: label.into(),
                rx: Mutex::new(rx),
            }),
            LinkOffer { tx },
        )
    }
}

impl Connector for OfferedLinks {
    fn label(&self) -> String {
        self.label.clone()
    }

    fn connect(&self) -> BoxFuture<'_, io::Result<BoxLink>> {
        Box::pin(async move {
            self.rx.lock().await.recv().await.ok_or_else(|| {
                io::Error::new(io::ErrorKind::NotConnected, "plus de liaison fournie")
            })
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::io::{AsyncReadExt, AsyncWriteExt};

    #[tokio::test]
    async fn liaison_fournie_par_la_plateforme() {
        let (conn, offer) = OfferedLinks::new("bluetooth HC-05");
        let (core_end, mut platform_end) = tokio::io::duplex(256);
        offer.offer(Box::new(core_end)).await.unwrap();
        let mut link = conn.connect().await.unwrap();
        platform_end.write_all(b"$GPGGA").await.unwrap();
        let mut buf = [0u8; 6];
        link.read_exact(&mut buf).await.unwrap();
        assert_eq!(&buf, b"$GPGGA");
        drop(offer);
        assert!(conn.connect().await.is_err());
        assert_eq!(conn.label(), "bluetooth HC-05");
    }

    #[tokio::test]
    async fn tcp_refuse_rend_une_erreur() {
        let l = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = l.local_addr().unwrap();
        drop(l);
        let c = TcpConnector {
            address: addr.to_string(),
        };
        assert!(c.connect().await.is_err());
    }
}
