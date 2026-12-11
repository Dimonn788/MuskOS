import { Nav } from './components/Nav'
import { Hero } from './components/Hero'
import { Stats } from './components/Stats'
import { Features } from './components/Features'
import { Editions } from './components/Editions'
import { Updates } from './components/Updates'
import { Download } from './components/Download'
import { Footer } from './components/Footer'

export default function App() {
  return (
    <>
      <a className="skip-link" href="#main">
        Перейти к содержимому
      </a>
      <div className="grain" aria-hidden="true" />
      <div className="vignette" aria-hidden="true" />

      <Nav />

      <main id="main">
        <Hero />
        <Stats />
        <Features />
        <Editions />
        <Updates />
        <Download />
      </main>

      <Footer />
    </>
  )
}
